
#include "logic/application.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <utility>

#include <cstdlib>

#include "espidfcpp/task.hpp"
#include "logic/mode_selection.hpp"
#include "logic/reboot.hpp"
#include "logic/web/configuration_web.hpp"
#include "logic/wifi_configuration.hpp"

namespace thermo::logic {

Application::Application(Board& board) noexcept
    : board_(board), led_task_(board)
{
}

void Application::update_mode() noexcept
{
    // Read the mode switches.
    espidfcpp::SwitchState switch_config_state = board_.switch_config().read();
    espidfcpp::SwitchState switch_run_state = board_.switch_run().read();
    mode_ = mode_from_switches(switch_config_state, switch_run_state);
}

void Application::initialize_state() noexcept
{
    // Minimum abount of time to delay to allow switches to debounce.
    std::chrono::milliseconds debounce_delay{500};

    auto before = std::chrono::steady_clock::now();

    led_task_.set_state(LedState::kBoot);

    configuration_data_ = read_configuration_data();

    wifi_radio_.init();

    auto after = std::chrono::steady_clock::now();
    auto duration = after - before;
    if (duration < debounce_delay) {
        std::chrono::milliseconds more_delay =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                debounce_delay - duration);
        espidfcpp::vTaskDelay(more_delay);
    }

    update_mode();
}

[[noreturn]] void Application::configure_state() noexcept
{
    ESP_LOGI(kTag, "Configure_state");

    led_task_.set_state(LedState::kConfig);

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
    // device might not be available.
    if (configuration_data_.wifi_.station_.ssid_presence() ==
        espidfcpp::SsidPresence::present) {
        error = wifi_radio_.start_station(configuration_data_.wifi_.station_);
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

    // Registers the page, config, script, and connectivity-test routes; the
    // object must outlive the server.
    web::ConfigurationWeb configuration_web(http_server_, configuration_data_,
                                            wifi_radio_);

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

    auto const host_name = wifi_radio_.ap_ip_address();
    if (host_name) {
        ESP_LOGI(kTag, "Configuration page at http://%s:8080/",
                 host_name->c_str());
    } else {
        ESP_LOGE(kTag, "Configuration page address unavailable: %s",
                 esp_err_to_name(host_name.error()));
    }

    for (;;) {
        if (configuration_web.reboot_requested()) {
            // reboot() waits before restarting, so the response is delivered.
            ESP_LOGI(kTag, "Configuration saved; rebooting");
            configuration_web.cancel_test();
            wifi_radio_.disarm_ap_monitor();
            logic::reboot();
        }

        // Moving the selector leaves Configure mode; rebooting re-reads the
        // switches and dispatches to the new mode.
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

[[noreturn]] void Application::run_state() noexcept
{
    ESP_LOGI(kTag, "run_state");
    led_task_.set_state(LedState::kRun);

    esp_err_t error =
        wifi_radio_.start_station(configuration_data_.wifi_.station_);
    if (error != ESP_OK) {
        char err_buf[64];
        ESP_LOGE(kTag, "Failed to start station %d %s", error,
                 esp_err_to_name_r(error, err_buf, sizeof(err_buf)));
    }

    do {
        espidfcpp::vTaskDelay(std::chrono::seconds{5});
    } while (false);
    logic::reboot();
}

[[noreturn]] void Application::off_state() noexcept
{
    ESP_LOGI(kTag, "off_state");
    logic::reboot();
}

[[noreturn]]
void Application::application_main(void) noexcept
{
    ESP_LOGI(kTag, "Starting application");

    initialize_state();
    switch (mode_) {
        case Mode::kOff:
            off_state();
        case Mode::kConfigure:
            configure_state();
        case Mode::kRun:
            run_state();
        case Mode::kInvalid:
            ESP_LOGE(kTag, "Mode switch poles both on; invalid state");
            logic::reboot();
    }
    std::unreachable();
}

}  // namespace thermo::logic