// Applies persisted WiFi settings to the application radio (§3.2, §3.9).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include "espidfcpp/wifi.hpp"
#include "logic/configuration_data.hpp"

namespace thermo::logic {

// Initializes `radio`, starts the stored access point, and starts the station
// only when the stored SSID is non-empty. Returns the first driver error, or
// `ESP_ERR_INVALID_ARG` when a stored field cannot fit the driver's buffers.
[[nodiscard]]
esp_err_t configure_wifi(espidfcpp::WifiRadio& radio,
                         ConfigurationData const& data) noexcept;

}  // namespace thermo::logic
