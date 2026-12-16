// Observation surface for the opt-in Linux hwsim WiFi backend. The normal
// stub keeps its own `hal_stub/esp_wifi_stub.hpp`; this header is only for the
// project that selects `THERMO_WIFI_BACKEND=HWSIM`.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_netif.h"
#include "esp_wifi.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>

namespace thermo::hwsim {

enum class Active : std::uint8_t { inactive = 0, active };

// Fixed credentials of the simulator's own BSS. While a station is
// configured, the backend's single BSS broadcasts these instead of the AP
// configuration, and the virtual station associates only when the typed
// station credentials match them exactly. No association to a real router
// ever happens; off-radio traffic leaves via the container's network
// namespace. The demo and the Bucket 6 page test use these values.
inline constexpr char kStationBssSsid[] = "STASSID";
inline constexpr char kStationBssPassword[] = "STAPASSWORD";

struct State {
    Active initialized{Active::inactive};
    // `esp_wifi_start()`/`esp_wifi_stop()`. Configuration received while the
    // driver is stopped is stored but must not launch hostapd yet.
    Active driver_started{Active::inactive};
    wifi_mode_t mode{WIFI_MODE_NULL};
    Active access_point_configured{Active::inactive};
    Active station_configured{Active::inactive};
    Active access_point_running{Active::inactive};
    // True while the running BSS broadcasts the fixed simulator station
    // credentials instead of the AP configuration.
    Active access_point_broadcasts_station{Active::inactive};
    Active station_running{Active::inactive};
    wifi_ap_config_t ap_config{};
    wifi_sta_config_t station_config{};
    esp_netif_ip_info_t station_ip_info{};
    esp_netif_dns_info_t station_dns_info{};
    esp_netif_dhcp_status_t station_dhcpc_status{ESP_NETIF_DHCP_INIT};
    std::uint32_t dhcpc_stop_calls{0};
    std::uint32_t dhcpc_start_calls{0};
    std::uint32_t set_station_ip_info_calls{0};
    std::uint32_t set_station_dns_info_calls{0};
    std::uint32_t access_point_starts{0};
    std::uint32_t station_starts{0};
};

[[nodiscard]] State const& state() noexcept;

// Test-only: terminate hostapd without marking the AP stopped, then post
// `WIFI_EVENT_AP_STOP`. The wrapper's liveness monitor must abort. Never call
// this from production paths.
void simulate_access_point_death() noexcept;

}  // namespace thermo::hwsim
