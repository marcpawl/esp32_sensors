// Observation surface for the opt-in Linux hwsim WiFi backend. The normal
// stub keeps its own `hal_stub/esp_wifi_stub.hpp`; this header is only for the
// project that selects `THERMO_WIFI_BACKEND=HWSIM`.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_wifi.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>

namespace thermo::hwsim {

enum class Active : std::uint8_t { inactive = 0, active };

struct State {
    Active initialized{Active::inactive};
    // `esp_wifi_start()`/`esp_wifi_stop()`. Configuration received while the
    // driver is stopped is stored but must not launch hostapd yet.
    Active driver_started{Active::inactive};
    wifi_mode_t mode{WIFI_MODE_NULL};
    Active access_point_configured{Active::inactive};
    Active station_configured{Active::inactive};
    Active access_point_running{Active::inactive};
    Active station_running{Active::inactive};
    wifi_ap_config_t ap_config{};
    wifi_sta_config_t station_config{};
    std::uint32_t access_point_starts{0};
    std::uint32_t station_starts{0};
};

[[nodiscard]] State const& state() noexcept;

// Test-only: terminate hostapd without marking the AP stopped, then post
// `WIFI_EVENT_AP_STOP`. The wrapper's liveness monitor must abort. Never call
// this from production paths.
void simulate_access_point_death() noexcept;

}  // namespace thermo::hwsim
