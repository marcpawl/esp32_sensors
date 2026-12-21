// Observation and control API for the host HTTPS OTA fake.
//
// On `linux` the ESP-IDF OTA components are empty, so `ota_stub.cpp`
// implements the C calls used by `espidfcpp::apply_https_ota` and
// `espidfcpp::mark_running_image_valid`. A test scripts the results, reads the
// requested URL, and counts calls. The default apply result is failure, so an
// unconfigured host build keeps the previous host behaviour.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>
#include <string>

namespace thermo::ota_stub {

struct State {
    esp_err_t apply_result = ESP_FAIL;
    esp_err_t mark_valid_result = ESP_OK;
    std::uint32_t apply_calls = 0;
    std::uint32_t mark_valid_calls = 0;
    std::string url;
};

void reset() noexcept;

// Result returned by `esp_https_ota()` for a valid configuration.
void set_apply_result(esp_err_t result) noexcept;

// Result returned by `esp_ota_mark_app_valid_cancel_rollback()`.
void set_mark_valid_result(esp_err_t result) noexcept;

[[nodiscard]] State const& state() noexcept;

}  // namespace thermo::ota_stub
