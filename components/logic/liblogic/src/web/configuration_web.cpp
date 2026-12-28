// HTTP handlers for the configuration page (§5.1.1, §6).
//
// Thin glue over the tested page renderer, submission merger, and NVS writer.
// No allocation: the response goes into the server's fixed body buffer.
#include "logic/web/configuration_web.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

#include <cstdlib>

#include "espidfcpp/ota.hpp"
#include "logic/configuration_data.hpp"
#include "logic/configuration_validation.hpp"
#include "logic/connectivity_test.hpp"
#include "logic/ota_update.hpp"
#include "logic/sensor_configuration.hpp"
#include "logic/web/configuration_page.hpp"
#include "logic/web/configuration_submission.hpp"

namespace thermo::logic::web {
namespace {

constexpr char kTag[] = "configuration_web";

// The connectivity task runs esp_http_client, whose TLS handshake needs several
// kilobytes; 4 KB overflowed. The task sleeps between steps, so the larger
// stack costs nothing while idle.
constexpr std::uint32_t kTestTaskStackBytes = 10 * 1024;

[[nodiscard]] std::uint32_t count_readable(
    espidfcpp::Ds18b20Readings const& readings) noexcept
{
    return static_cast<std::uint32_t>(std::ranges::count_if(
        readings, [](espidfcpp::TemperatureSensorReading const& reading) {
            return reading.temperature_.has_value();
        }));
}

}  // namespace

ConfigurationWeb* ConfigurationWeb::active_ = nullptr;

[[nodiscard]] OtaResult ChipOtaApplier::operator()(char const* url) noexcept
{
    return espidfcpp::apply_https_ota(url) == espidfcpp::OtaApplyResult::applied
               ? OtaResult::success
               : OtaResult::failed;
}

ConfigurationWeb::ConfigurationWeb(ConfigurationServer& server,
                                   ConfigurationData& data,
                                   espidfcpp::WifiRadio& radio,
                                   espidfcpp::Ds18b20& sensors) noexcept
    : data_(data),
      sensors_(sensors),
      ntp_client_(),
      http_client_(),
      operational_data_(),
      connectivity_test_(radio, ntp_client_, http_client_, operational_data_),
      manual_update_(ChipOtaApplier{})
{
    active_ = this;
    // The root route matches every path, so it is registered last.
    (void)server.register_route("/config", submit_handler);
    (void)server.register_route("/config.js", script_handler);
    (void)server.register_route("/test", test_handler);
    (void)server.register_route("/update", update_handler);
    (void)server.register_route("/", form_handler);

    // The host suites never construct ConfigurationWeb (they drive
    // ConnectivityTest directly, with fakes and an explicit clock), so
    // this task exists only in the real applications, chip and linux
    // alike. Guarding it out on linux left the simulator's test forever
    // at `running`, because nothing else calls `step()`.
    TaskHandle_t handle = nullptr;
    BaseType_t const created =
        xTaskCreate(&ConfigurationWeb::test_task_entry, "conn_test",
                    kTestTaskStackBytes, this, tskIDLE_PRIORITY + 4, &handle);
    if (created != pdPASS) {
        ESP_LOGE(kTag, "connectivity test task creation failed");
        abort();
    }
    test_task_.reset(handle);
}

ConfigurationWeb::~ConfigurationWeb() noexcept
{
    test_task_.reset();
    if (active_ == this) {
        active_ = nullptr;
    }
}

[[nodiscard]] espidfcpp::HttpResponse ConfigurationWeb::form_handler(
    Context& ctx) noexcept
{
    if (active_ == nullptr) {
        return {.status = espidfcpp::HttpStatus::kServiceUnavailable,
                .content_type = "text/plain"};
    }
    if (ctx.request.method != espidfcpp::HttpMethod::kGet) {
        return {.status = espidfcpp::HttpStatus::kMethodNotAllowed,
                .content_type = "text/plain"};
    }
    // The root route is a catch-all prefix, so reject paths it should not
    // serve. `/` normalizes to the empty path.
    if (!ctx.request.uri.empty()) {
        return {.status = espidfcpp::HttpStatus::kNotFound,
                .content_type = "text/plain"};
    }

    auto const scan_result = active_->scan_and_merge_sensors();
    espidfcpp::Ds18b20Readings readings;
    std::optional<espidfcpp::Ds18b20Error> sensor_error;
    if (scan_result.has_value()) {
        readings = *scan_result;
    } else {
        sensor_error = scan_result.error();
    }
    const std::uint32_t sequence = active_->next_render_sequence();
    configuration_page::render_form(active_->data_, ConfigurationErrors{},
                                    readings, sequence, ctx.body, sensor_error);
    ESP_LOGI(kTag, "render #%u: GET / (sensors found %u, readable %u)",
             static_cast<unsigned int>(sequence),
             static_cast<unsigned int>(readings.size()),
             static_cast<unsigned int>(count_readable(readings)));
    return {.status = espidfcpp::HttpStatus::kOk,
            .content_type = "text/html",
            .no_cache = true};
}

[[nodiscard]] espidfcpp::HttpResponse ConfigurationWeb::script_handler(
    Context& ctx) noexcept
{
    if (active_ == nullptr) {
        return {.status = espidfcpp::HttpStatus::kServiceUnavailable,
                .content_type = "text/plain"};
    }
    if (ctx.request.method != espidfcpp::HttpMethod::kGet) {
        return {.status = espidfcpp::HttpStatus::kMethodNotAllowed,
                .content_type = "text/plain"};
    }
    if (ctx.request.uri != "/config.js") {
        return {.status = espidfcpp::HttpStatus::kNotFound,
                .content_type = "text/plain"};
    }

    const std::string_view body = configuration_page::script();
    ctx.body.append(body.data(), body.size());
    return {.status = espidfcpp::HttpStatus::kOk,
            .content_type = "text/javascript",
            .max_age = configuration_page::kScriptMaxAgeSeconds};
}

[[nodiscard]] espidfcpp::HttpResponse ConfigurationWeb::submit_handler(
    Context& ctx) noexcept
{
    if (active_ == nullptr) {
        return {.status = espidfcpp::HttpStatus::kServiceUnavailable,
                .content_type = "text/plain"};
    }
    if (ctx.request.method != espidfcpp::HttpMethod::kPost) {
        return {.status = espidfcpp::HttpStatus::kMethodNotAllowed,
                .content_type = "text/plain"};
    }
    if (ctx.request.uri != "/config") {
        return {.status = espidfcpp::HttpStatus::kNotFound,
                .content_type = "text/plain"};
    }
    if (active_->manual_update_.active()) {
        return {.status = espidfcpp::HttpStatus::kConflict,
                .content_type = "text/plain"};
    }

    const auto submission =
        configuration_submission::apply_submission(active_->data_, ctx.request);
    if (submission.status != configuration_submission::SubmissionStatus::kOk) {
        // Re-render the form with the submitted values and per-field errors;
        // NVS is untouched. The scan only classifies the candidate's rows
        // for display: no merge, so nothing the user submitted is dropped
        // or renamed, and nothing is persisted.
        auto const read_result = active_->sensors_.read();
        espidfcpp::Ds18b20Readings readings;
        std::optional<espidfcpp::Ds18b20Error> sensor_error;
        if (read_result.has_value()) {
            readings = *read_result;
        } else {
            const auto text = espidfcpp::to_string(read_result.error());
            ESP_LOGE(kTag, "Sensor scan failed: %.*s",
                     static_cast<int>(text.size()), text.data());
            sensor_error = read_result.error();
        }
        const std::uint32_t sequence = active_->next_render_sequence();
        configuration_page::render_form(submission.candidate, submission.errors,
                                        readings, sequence, ctx.body,
                                        sensor_error);
        ESP_LOGI(kTag,
                 "render #%u: POST /config rejected (sensors found %u, "
                 "readable %u)",
                 static_cast<unsigned int>(sequence),
                 static_cast<unsigned int>(readings.size()),
                 static_cast<unsigned int>(count_readable(readings)));
        return {.status = espidfcpp::HttpStatus::kBadRequest,
                .content_type = "text/html",
                .no_cache = true};
    }

    // Write only the fields the page posted, so unchanged keys keep their
    // stored values, then publish the candidate and ask for a reboot.
    write_configuration_fields(submission.candidate, submission.changed_fields);
    active_->data_ = submission.candidate;
    active_->reboot_requested_ = true;

    const std::uint32_t sequence = active_->next_render_sequence();
    configuration_page::render_saved(sequence, ctx.body);
    ESP_LOGI(kTag, "render #%u: POST /config saved",
             static_cast<unsigned int>(sequence));
    return {.status = espidfcpp::HttpStatus::kOk,
            .content_type = "text/html",
            .no_cache = true};
}

[[nodiscard]] espidfcpp::HttpResponse ConfigurationWeb::test_handler(
    Context& ctx) noexcept
{
    if (active_ == nullptr) {
        return {.status = espidfcpp::HttpStatus::kServiceUnavailable,
                .content_type = "text/plain"};
    }
    if (ctx.request.uri != "/test") {
        return {.status = espidfcpp::HttpStatus::kNotFound,
                .content_type = "text/plain"};
    }

    if (ctx.request.method == espidfcpp::HttpMethod::kGet) {
        write_operational_json(active_->operational_data_.read().model,
                               ctx.body);
        return {.status = espidfcpp::HttpStatus::kOk,
                .content_type = "application/json",
                .no_cache = true};
    }

    if (active_->manual_update_.active()) {
        return {.status = espidfcpp::HttpStatus::kConflict,
                .content_type = "text/plain"};
    }

    const auto request = parse_test_request(ctx.request);
    if (!request) {
        return {.status = espidfcpp::HttpStatus::kBadRequest,
                .content_type = "text/plain"};
    }

    if (active_->connectivity_test_.start(*request, monotonic_ms()) ==
        ConnectivityTest<espidfcpp::WifiRadio, espidfcpp::NtpClient,
                         espidfcpp::HttpClient>::StartResult::busy) {
        return {.status = espidfcpp::HttpStatus::kConflict,
                .content_type = "text/plain"};
    }

    ctx.body += "started";
    return {.status = espidfcpp::HttpStatus::kAccepted,
            .content_type = "text/plain",
            .no_cache = true};
}

[[nodiscard]] espidfcpp::HttpResponse ConfigurationWeb::update_handler(
    Context& ctx) noexcept
{
    if (active_ == nullptr) {
        return {.status = espidfcpp::HttpStatus::kServiceUnavailable,
                .content_type = "text/plain"};
    }
    if (ctx.request.uri != "/update") {
        return {.status = espidfcpp::HttpStatus::kNotFound,
                .content_type = "text/plain"};
    }

    if (ctx.request.method == espidfcpp::HttpMethod::kGet) {
        write_manual_update_json(active_->manual_update_.state(),
                                 active_->manual_update_.latest_tag(),
                                 ctx.body);
        return {.status = espidfcpp::HttpStatus::kOk,
                .content_type = "application/json",
                .no_cache = true};
    }

    const std::optional<UpdateTag> requested =
        parse_update_request(ctx.request);
    if (!requested) {
        return {.status = espidfcpp::HttpStatus::kBadRequest,
                .content_type = "text/plain"};
    }
    if (active_->connectivity_test_.running()) {
        return {.status = espidfcpp::HttpStatus::kConflict,
                .content_type = "text/plain"};
    }

    const auto snapshot = active_->operational_data_.read().model;
    const std::string_view latest(snapshot.destination.latest_tag.c_str(),
                                  snapshot.destination.latest_tag.size());
    const std::string_view requested_tag(requested->c_str(), requested->size());
    if (!snapshot.destination.update_available || latest != requested_tag) {
        return {.status = espidfcpp::HttpStatus::kBadRequest,
                .content_type = "text/plain"};
    }

    switch (active_->manual_update_.start(requested_tag)) {
        case ManualOtaUpdate<ChipOtaApplier>::StartResult::busy:
            return {.status = espidfcpp::HttpStatus::kConflict,
                    .content_type = "text/plain"};
        case ManualOtaUpdate<ChipOtaApplier>::StartResult::unavailable:
            return {.status = espidfcpp::HttpStatus::kBadRequest,
                    .content_type = "text/plain"};
        case ManualOtaUpdate<ChipOtaApplier>::StartResult::started:
            break;
    }

    ctx.body += "started";
    return {.status = espidfcpp::HttpStatus::kAccepted,
            .content_type = "text/plain",
            .no_cache = true};
}

void ConfigurationWeb::test_task_entry(void* arg) noexcept
{
    auto* const self = static_cast<ConfigurationWeb*>(arg);
    for (;;) {
        if (self->manual_update_.pending()) {
            if (self->manual_update_.apply_pending() == OtaResult::success) {
                ESP_LOGI(kTag, "Manual firmware update applied; rebooting");
                self->reboot_requested_ = true;
            } else {
                ESP_LOGE(kTag,
                         "Manual firmware update failed; keeping the "
                         "current firmware");
            }
        }
        if (self->connectivity_test_.running()) {
            self->connectivity_test_.step(monotonic_ms());
        }
        espidfcpp::vTaskDelay(std::chrono::milliseconds{50});
    }
}

std::uint32_t ConfigurationWeb::next_render_sequence() noexcept
{
    return ++render_sequence_;
}

std::expected<espidfcpp::Ds18b20Readings, espidfcpp::Ds18b20Error>
ConfigurationWeb::scan_and_merge_sensors() noexcept
{
    auto const result = sensors_.read();
    if (!result.has_value()) {
        const auto text = espidfcpp::to_string(result.error());
        ESP_LOGE(kTag, "Sensor scan failed: %.*s",
                 static_cast<int>(text.size()), text.data());
        return std::unexpected(result.error());
    }
    auto readings = *result;
    if (update_sensor_configuration(data_.sensor_name_mappings_, readings) ==
        ConfigurationChanged::kChanged) {
        ConfigurationFields fields;
        fields.push_back(ConfigurationField::kSensorNames);
        write_configuration_fields(data_, fields);
    }
    return readings;
}

}  // namespace thermo::logic::web
