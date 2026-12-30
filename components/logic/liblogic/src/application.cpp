
#include "logic/application.hpp"
#include <ranges>

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#include "nvs_flash.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <utility>
#include <variant>

#include <cstdlib>

#include "espidfcpp/deep_sleep.hpp"
#include "espidfcpp/nvs.hpp"
#include "espidfcpp/ota.hpp"
#include "espidfcpp/task.hpp"
#include "logic/mode_selection.hpp"
#include "logic/ntp_schedule.hpp"
#include "logic/ota_update.hpp"
#include "logic/payload.hpp"
#include "logic/reboot.hpp"
#include "logic/receiver_response.hpp"
#include "logic/reset_gesture.hpp"
#include "logic/sensor_configuration.hpp"
#include "logic/sensor_sample.hpp"
#include "logic/web/configuration_web.hpp"
#include "logic/wifi_configuration.hpp"

namespace thermo::logic {
namespace {

// The boot debounce is also the head start on the user-visible reset hold.
constexpr std::chrono::milliseconds kBootDebounceDelay{500};
constexpr std::chrono::milliseconds kResetHoldTime =
    std::chrono::seconds{10} - kBootDebounceDelay;

std::chrono::milliseconds steady_clock_milliseconds() noexcept
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch());
}

std::int64_t system_clock_epoch_seconds() noexcept
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool reset_button_pressed(Board& board) noexcept
{
    return board.reset_button().read() == espidfcpp::SwitchState::kOn;
}

}  // namespace

Application::Application(Board& board, RtcDataStore& rtc_data_store) noexcept
    : board_(board),
      rtc_data_store_(rtc_data_store),
      uploader_(UploadAttempt{*this}, task_delay_),
      led_task_(board)
{
}

void Application::update_mode() noexcept
{
    mode_ = mode_from_switches(board_.switch_config().read());
}

Application::SensorScan Application::update_sensor_configuration()
{
    auto const result = board_.sensors().read();
    if (!result.has_value()) {
        const auto text = espidfcpp::to_string(result.error());
        ESP_LOGE(kTag, "Sensor scan failed: %.*s",
                 static_cast<int>(text.size()), text.data());
        return std::unexpected(result.error());
    }
    auto const& readings = *result;
    auto& mappings = configuration_data_.sensor_name_mappings_;
    auto changed = logic::update_sensor_configuration(mappings, readings);
    if (changed == ConfigurationChanged::kChanged) {
        write_configuration_data(configuration_data_);
    }
    return *result;
}

Application::SensorScan Application::initialize_state() noexcept
{
    // Turn on the sensors power
    board_.power().on();
    // The mode switch is read through its GPIO.

    // Measuring when all powered items were turned on.
    auto before = std::chrono::steady_clock::now();

    led_task_.set_state(LedState::kBoot);

    configuration_data_ = read_configuration_data();

    esp_err_t error = chip_temperature_.init();
    ESP_ERROR_CHECK(error);

    // Initialize the wifi radio after checking the sensor
    // configuration since if we reboot after modifying the
    // configuration, we can avoid the radio power consumption.
    wifi_radio_.init();

    auto after = std::chrono::steady_clock::now();
    auto duration = after - before;
    if (duration < kBootDebounceDelay) {
        std::chrono::milliseconds more_delay =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                kBootDebounceDelay - duration);
        espidfcpp::vTaskDelay(more_delay);
    }

    // We need to have the sensors powered up, and wait for them
    // to initialize before we search for them.
    auto const sensor_scan = update_sensor_configuration();

    update_mode();

    // Start the reset indication before Configure mode takes over, so the
    // tail of the boot debounce is visible too.
    if (mode_ == Mode::kConfigure && reset_button_pressed(board_)) {
        led_task_.set_state(LedState::kConfig_reset);
    }
    return sensor_scan;
}

[[noreturn]] void Application::configure_state() noexcept
{
    ESP_LOGI(kTag, "Configure_state");

    ResetGesture reset_gesture{kResetHoldTime};
    reset_gesture.start(reset_button_pressed(board_),
                        steady_clock_milliseconds());
    led_task_.set_state(reset_gesture.active() ? LedState::kConfig_reset
                                               : LedState::kConfig);

    // The station interface is enabled up front, even without credentials, so
    // the driver already runs as APSTA and a later credential test can change
    // the station without restarting the driver (which would drop this AP).
    esp_err_t error = wifi_radio_.enable_station();
    if (error != ESP_OK) {
        ESP_LOGE(kTag, "Failed to enable the station");
        wifi_radio_.disarm_ap_monitor();
        logic::reboot();
    }

    error = wifi_radio_.start_ap(configuration_data_.wifi_.access_point_);
    if (error != ESP_OK) {
        ESP_LOGE(kTag, "Failed to start AP");
        wifi_radio_.disarm_ap_monitor();
        logic::reboot();
    }
    // Try to have the station connect, failure is acceptable since the remote
    // device might not be available. An empty SSID or both addressing toggles
    // off means no station.
    ConnectionSettings const settings{
        .static_ip_enabled = configuration_data_.addressing_.static_ip_enabled_,
        .dhcp_enabled = configuration_data_.addressing_.dhcp_enabled_,
    };
    ConnectionPolicy configure_policy{
        settings,
        configuration_data_.wifi_.station_.ssid_presence() ==
            espidfcpp::SsidPresence::present,
        std::holds_alternative<RtcData::Valid>(rtc_data_store_.load().ap),
    };
    if (configure_policy.station_enabled()) {
        error = wifi_radio_.start_station(
            make_station_config(configure_policy.attempt()));
        if (error == ESP_OK) {
            ESP_LOGI(kTag, "Wifi station started %s",
                     configuration_data_.wifi_.station_.ssid.c_str());
        } else {
            ESP_LOGW(kTag, "Failed to start station");
        }
    }

    // The final AP start comes from the station's APSTA mode change, so wait
    // for that start and its DHCP server before advertising the page.
    wifi_radio_.wait_until_ap_ready();
    ESP_LOGI(kTag, "SoftAP ready %s",
             configuration_data_.wifi_.access_point_.ssid.c_str());

    // The AP wait can hide a release, and this checkpoint cannot have armed
    // yet; it only cancels or arms, so the LED reflects the current hold.
    (void)reset_gesture.update(reset_button_pressed(board_),
                               steady_clock_milliseconds());
    led_task_.set_state(reset_gesture.active() ? LedState::kConfig_reset
                                               : LedState::kConfig);

    // Registers the page, config, script, and connectivity-test routes; the
    // object must outlive the server.
    web::ConfigurationWeb configuration_web(http_server_, configuration_data_,
                                            wifi_radio_, board_.sensors());

    // Shared by the post-start checkpoint and the loop: the gesture acted
    // only after the page and server exist, so tear them down before the
    // erase.
    auto reset_to_factory_defaults = [&]() {
        ESP_LOGW(kTag, "Reset gesture complete; erasing NVS");
        led_task_.set_state(LedState::kConfig_reset);

        configuration_web.cancel_test();

        esp_err_t reset_error = http_server_.stop();
        if (reset_error != ESP_OK) {
            ESP_LOGE(kTag, "HTTP server stop failed: %s",
                     esp_err_to_name(reset_error));
            abort();
        }

        wifi_radio_.disarm_ap_monitor();
        reset_error = wifi_radio_.stop_station();
        if (reset_error != ESP_OK) {
            ESP_LOGE(kTag, "Station stop failed: %s",
                     esp_err_to_name(reset_error));
            abort();
        }
        reset_error = wifi_radio_.stop_ap();
        if (reset_error != ESP_OK) {
            ESP_LOGE(kTag, "AP stop failed: %s", esp_err_to_name(reset_error));
            abort();
        }

        espidfcpp::Nvs<espidfcpp::NvsMode::ReadWrite>::deinit_nvs_flash();

        reset_error = nvs_flash_erase();
        if (reset_error != ESP_OK) {
            ESP_LOGE(kTag, "NVS erase failed: %s",
                     esp_err_to_name(reset_error));
            abort();
        }

        logic::reboot();
    };

    http_server_.set_port(8080);
    // The config page renders into a static response buffer, but the POST
    // handler holds a full `ConfigurationData` candidate on the HTTP task
    // stack; the ESP-IDF default 4 KB is too tight for it.
    http_server_.set_stack_size(8192);
    const esp_err_t server_error = http_server_.start();
    if (server_error != ESP_OK) {
        ESP_LOGE(kTag, "Failed to start HTTP server");
        wifi_radio_.disarm_ap_monitor();
        logic::reboot();
    }

    // The page and server now exist, so a reset armed before or during the
    // start can run its teardown here.
    if (reset_gesture.update(reset_button_pressed(board_),
                             steady_clock_milliseconds()) ==
        ResetGestureAction::kReset) {
        reset_to_factory_defaults();
    }
    led_task_.set_state(reset_gesture.active() ? LedState::kConfig_reset
                                               : LedState::kConfig);

    auto const host_name = wifi_radio_.ap_ip_address();
    if (host_name) {
        ESP_LOGI(kTag, "Configuration page at http://%s:8080/",
                 host_name->c_str());
    } else {
        ESP_LOGE(kTag, "Configuration page address unavailable: %s",
                 esp_err_to_name(host_name.error()));
    }

    for (;;) {
        if (reset_gesture.update(reset_button_pressed(board_),
                                 steady_clock_milliseconds()) ==
            ResetGestureAction::kReset) {
            reset_to_factory_defaults();
        }
        led_task_.set_state(reset_gesture.active() ? LedState::kConfig_reset
                                                   : LedState::kConfig);

        if (configuration_web.reboot_requested()) {
            // reboot() waits before restarting, so the response is delivered.
            ESP_LOGI(kTag, "Configuration saved; rebooting");
            configuration_web.cancel_test();
            wifi_radio_.disarm_ap_monitor();
            logic::reboot();
        }

        // Moving the mode switch leaves Configure mode; rebooting re-reads it
        // and dispatches to the new mode.
        update_mode();
        if (mode_ != Mode::kConfigure) {
            ESP_LOGI(kTag, "Mode changed; rebooting");
            configuration_web.cancel_test();
            wifi_radio_.disarm_ap_monitor();
            logic::reboot();
        }

        espidfcpp::vTaskDelay(std::chrono::milliseconds{200});
    }
}

espidfcpp::StationConfig Application::make_station_config(
    StationAttempt const& attempt) noexcept
{
    espidfcpp::StationConfig config = configuration_data_.wifi_.station_;
    config.addressing = {};
    if (attempt.addressing == StationAddressingChoice::kStaticIp) {
        config.addressing.mode = espidfcpp::AddressingMode::static_ip;
        config.addressing.ip = configuration_data_.addressing_.static_ip_;
        config.addressing.gateway =
            configuration_data_.addressing_.static_gateway_;
        config.addressing.netmask =
            configuration_data_.addressing_.static_netmask_;
        config.addressing.dns = configuration_data_.addressing_.static_dns_;
    }

    config.cached_ap = {};
    if (attempt.scan == StationScan::kCachedAp) {
        RtcData const cached = rtc_data_store_.load();
        if (auto const* ap = std::get_if<RtcData::Valid>(&cached.ap)) {
            config.cached_ap.bssid = ap->bssid;
            config.cached_ap.channel = ap->channel;
            config.cached_ap.valid = true;
        }
    }
    return config;
}

bool Application::station_ap_not_found(esp_err_t error) const noexcept
{
    return error == ESP_ERR_TIMEOUT && wifi_radio_.station_ap_not_found();
}

void Application::learn_connected_ap() noexcept
{
    std::optional<espidfcpp::CachedAp> const connected =
        wifi_radio_.connected_ap_info();
    if (!connected.has_value() || !connected->valid) {
        ESP_LOGW(kTag, "Station connected but AP info is unavailable");
        return;
    }
    RtcData const updated =
        learned_ap_update(rtc_data_store_.load(), connected);
    rtc_data_store_.store(updated);
    if (auto const* ap = std::get_if<RtcData::Valid>(&updated.ap)) {
        ESP_LOGI(kTag, "Cached AP learned on channel %u", ap->channel);
    }
}

bool Application::start_station(ConnectionPolicy& policy) noexcept
{
    if (!policy.station_enabled()) {
        ESP_LOGW(kTag, "Wi-Fi station disabled by SSID or addressing toggles");
        return false;
    }

    for (;;) {
        StationAttempt const attempt = policy.attempt();
        espidfcpp::StationConfig const config = make_station_config(attempt);
        ESP_LOGI(
            kTag, "Starting station (%s, %s)",
            attempt.addressing == StationAddressingChoice::kStaticIp
                ? "static IP"
                : "DHCP",
            attempt.scan == StationScan::kCachedAp ? "cached AP" : "full scan");
        esp_err_t error = wifi_radio_.start_station(config);
        if (error == ESP_OK) {
            error = wifi_radio_.wait_until_station_ready();
        }
        if (error == ESP_OK) {
            learn_connected_ap();
            return true;
        }

        char err_buf[64];
        ESP_LOGE(kTag, "Station attempt failed %d %s", error,
                 esp_err_to_name_r(error, err_buf, sizeof(err_buf)));
        ConnectionFailure const failure =
            station_ap_not_found(error) ? ConnectionFailure::kApNotFound
                                        : ConnectionFailure::kConnectivity;
        ConnectionAction const action = policy.station_failed(failure);
        if (action == ConnectionAction::kRetryFullScan) {
            ESP_LOGW(kTag, "AP not found with cached AP; retrying full scan");
            continue;
        }
        if (action == ConnectionAction::kRetryWithDhcp) {
            ESP_LOGW(kTag,
                     "Static addressing failed; falling back to DHCP and "
                     "retrying the station");
            continue;
        }
        return false;
    }
}

Application::SystemTimeResult Application::update_system_time() noexcept
{
    espidfcpp::NtpClient ntp;

    auto const& ntp_host = configuration_data_.connectivity_.ntp_host;
    auto const result = ntp.sync(ntp_host.c_str());
    if (!result.has_value()) {
        auto const error = result.error();
        ESP_LOGE(kTag, "NTP sync failed: %s (%s)", ntp_host.c_str(),
                 esp_err_to_name(error));
        return SystemTimeResult::FAIL;
    }
    RtcData data = rtc_data_store_.load();
    data.ntp_time = result.value();
    rtc_data_store_.store(data);
    ESP_LOGI(kTag, "NTP sync: %s", ntp_host.data());
    return SystemTimeResult::SUCCESS;
}

[[nodiscard]] Application::PostMeasurementsResult
Application::try_post_measurements(Payload const& payload) noexcept
{
    receiver_response_ = {};
    auto const result =
        http_client_.post(configuration_data_.connectivity_.destination.c_str(),
                          payload.c_str(), payload.size());

    if (!result.has_value()) {
        if (auto const* transport =
                std::get_if<espidfcpp::HttpTransportError>(&result.error())) {
            ESP_LOGW(kTag, "Measurement POST failed: %s",
                     esp_err_to_name(transport->error));
        } else {
            auto const& status =
                std::get<espidfcpp::HttpStatusError>(result.error());
            ESP_LOGW(kTag, "Measurement POST returned HTTP %d",
                     status.response.http_status);
        }
        return PostMeasurementsResult::FAIL;
    }

    const ReceiverResponse receiver = parse_receiver_response(*result);
    if (receiver.outcome != ReceiverOutcome::ok) {
        ESP_LOGW(kTag, "Measurement POST was rejected: %.*s",
                 static_cast<int>(result->body.size()), result->body.data());
        return PostMeasurementsResult::FAIL;
    }

    receiver_response_ = receiver;
    ESP_LOGI(kTag, "Measurement POST succeeded");
    return PostMeasurementsResult::SUCCESS;
}

Application::PostMeasurementsResult Application::post_measurements(
    SensorsSample const& sample) noexcept
{
    return uploader_.post(sample) ? PostMeasurementsResult::SUCCESS
                                  : PostMeasurementsResult::FAIL;
}

void Application::post_measurements(ConnectionPolicy policy,
                                    SensorsSample sensors_sample)
{
    if (post_measurements(sensors_sample) == PostMeasurementsResult::FAIL) {
        if (policy.operation_failed() ==
            OperationFailureAction::kReconnectWithDhcp) {
            ESP_LOGW(kTag,
                     "POST failed with static addressing; falling back to "
                     "DHCP and retrying POST: %s",
                     kDuplicatePostWarning);
            if (!start_station(policy) || post_measurements(sensors_sample) ==
                                              PostMeasurementsResult::FAIL) {
                ESP_LOGE(kTag,
                         "Measurement POST failed after DHCP fallback; "
                         "rebooting");
                logic::reboot();
            }
        } else {
            ESP_LOGE(kTag, "Measurement POST failed; rebooting");
            logic::reboot();
        }
    }
}

SensorsSample Application::get_measurements(SensorScan const& sensor_scan)
{
    auto const sample_time = std::chrono::time_point_cast<std::chrono::seconds>(
        std::chrono::system_clock::now());
    auto const maybe_temperature = chip_temperature_.read();
    if (!maybe_temperature.has_value()) {
        ESP_ERROR_CHECK(maybe_temperature.error());
        std::unreachable();
    }

    if (sensor_scan.has_value()) {
        for (auto const& reading : *sensor_scan) {
            const auto device_id =
                espidfcpp::format_device_id(reading.device_id_);
            if (!reading.temperature_.has_value()) {
                ESP_LOGW(kTag, "Sensor %s is unreadable", device_id.c_str());
            }
            const auto& mappings = configuration_data_.sensor_name_mappings_;
            if (!std::ranges::any_of(
                    mappings, [&reading](SensorNameMapping const& mapping) {
                        return mapping.device_id_ == reading.device_id_;
                    })) {
                ESP_LOGW(kTag, "Sensor %s has no mapping; using ROM ID",
                         device_id.c_str());
            }
        }
    }

    return build_sensors_sample(sample_time, maybe_temperature.value(),
                                configuration_data_.sensor_name_mappings_,
                                sensor_scan);
}

[[noreturn]] void Application::run_state(SensorScan const& sensor_scan) noexcept
{
    ESP_LOGI(kTag, "run_state");
    led_task_.set_state(LedState::kRun);

    ConnectionSettings const settings{
        .static_ip_enabled = configuration_data_.addressing_.static_ip_enabled_,
        .dhcp_enabled = configuration_data_.addressing_.dhcp_enabled_,
    };
    RtcData const retained = rtc_data_store_.load();
    ConnectionPolicy policy{
        settings,
        configuration_data_.wifi_.station_.ssid_presence() ==
            espidfcpp::SsidPresence::present,
        std::holds_alternative<RtcData::Valid>(retained.ap),
    };
    if (!start_station(policy)) {
        ESP_LOGE(kTag, "Station could not connect; rebooting");
        logic::reboot();
    }
    if (ntp_sync_due(retained.ntp_time, system_clock_epoch_seconds())) {
        if (update_system_time() == SystemTimeResult::FAIL) {
            if (policy.operation_failed() ==
                OperationFailureAction::kReconnectWithDhcp) {
                ESP_LOGW(
                    kTag,
                    "NTP failed with static addressing; falling back to DHCP "
                    "and retrying NTP");
                if (!start_station(policy) ||
                    update_system_time() == SystemTimeResult::FAIL) {
                    ESP_LOGE(kTag, "NTP failed after DHCP fallback; rebooting");
                    logic::reboot();
                }
            } else {
                ESP_LOGE(kTag, "NTP failed; rebooting");
                logic::reboot();
            }
        }
    } else {
        ESP_LOGI(kTag, "NTP sync skipped: last %u, now %lld s",
                 retained.ntp_time,
                 static_cast<long long>(system_clock_epoch_seconds()));
    }

    SensorsSample sensors_sample = get_measurements(sensor_scan);

    post_measurements(policy, sensors_sample);

    // A successful readings POST may report a newer release. Apply it before
    // powering the sensors off and sleeping, so the rebooted firmware posts
    // again promptly. A failed update leaves the current image running and
    // simply falls through to the normal sleep; the next cycle retries.
    auto apply_ota = [](char const* url) noexcept {
        return espidfcpp::apply_https_ota(url) ==
                       espidfcpp::OtaApplyResult::applied
                   ? OtaResult::success
                   : OtaResult::failed;
    };
    auto reboot_after_update = []() noexcept {
        ESP_LOGI(kTag, "Firmware update applied; rebooting");
        logic::reboot();
    };
    AutomaticOtaUpdate automatic_update{apply_ota, reboot_after_update};
    const AutomaticUpdateResult update_result = automatic_update.apply(
        configuration_data_.auto_update_, receiver_response_);
    if (update_result == AutomaticUpdateResult::failed) {
        ESP_LOGW(
            kTag,
            "Automatic firmware update failed; continuing current firmware");
    }

    sleep_for_poll_interval();
}

[[noreturn]] void Application::sleep_for_poll_interval() noexcept
{
    board_.power().off();
    espidfcpp::deep_sleep(std::chrono::seconds{
        configuration_data_.connectivity_.poll_interval_seconds});
}

[[noreturn]]
void Application::application_main(void) noexcept
{
    ESP_LOGI(kTag, "Starting application");

    auto const sensor_scan = initialize_state();
    // Confirm a freshly booted image once normal startup has succeeded. The
    // bootloader rolls back an update that crashes, resets, or loses power
    // before reaching this point.
    espidfcpp::mark_running_image_valid();
    switch (mode_) {
        case Mode::kConfigure:
            configure_state();
        case Mode::kRun:
            run_state(sensor_scan);
    }
    std::unreachable();
}

}  // namespace thermo::logic