// NVS-backed configuration persistence (§5.2).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <string>

#include "app_config.hpp"

namespace thermo {

// Loads configuration from NVS into `out`, applying spec defaults for any key
// that is absent (fresh device). On a fresh device, factory-default NVS keys
// are written so the config page reflects them immediately.
[[nodiscard]] esp_err_t config_load(Config& out) noexcept;

// Persists every field of `cfg` to NVS under namespace "thermo_cfg".
[[nodiscard]] esp_err_t config_save(const Config& cfg) noexcept;

// Erases the configuration namespace (used for factory reset).
[[nodiscard]] esp_err_t config_reset() noexcept;

// Derives the factory-default AP SSID (ESP32-Thermo-XXXX) from the base MAC.
[[nodiscard]] std::string default_ap_ssid() noexcept;

}  // namespace thermo
