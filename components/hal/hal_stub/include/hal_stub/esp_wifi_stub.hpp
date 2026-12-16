// Observation API for the linux-only ESP-IDF WiFi driver fake.
//
// The fake is registered under the real ESP-IDF include paths, so wrapper
// sources use the same `esp_wifi.h` spelling on both targets. This header is
// stub-only and lets host tests reset and inspect the fake driver state.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_netif.h"
#include "esp_wifi.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <array>
#include <cstdint>

namespace thermo::wifi_stub {

enum class DriverState : std::uint8_t { stopped = 0, started };

struct State {
    std::uint32_t init_calls{};
    std::uint32_t deinit_calls{};
    std::uint32_t set_storage_calls{};
    std::uint32_t set_mode_calls{};
    std::uint32_t start_calls{};
    std::uint32_t stop_calls{};
    std::uint32_t set_ap_config_calls{};
    std::uint32_t set_station_config_calls{};
    std::uint32_t connect_calls{};
    std::uint32_t disconnect_calls{};
    std::uint32_t create_ap_netif_calls{};
    std::uint32_t create_station_netif_calls{};
    std::uint32_t destroy_ap_netif_calls{};
    std::uint32_t destroy_station_netif_calls{};
    std::uint32_t dhcps_stop_calls{};
    std::uint32_t set_ap_ip_info_calls{};
    std::uint32_t dhcps_start_calls{};
    std::uint32_t get_ap_ip_info_calls{};
    std::uint32_t dhcpc_stop_calls{};
    std::uint32_t dhcpc_start_calls{};
    std::uint32_t set_station_ip_info_calls{};
    std::uint32_t set_station_dns_info_calls{};
    std::uint32_t ap_start_events{};
    std::uint32_t ap_stop_events{};
    std::uint32_t sta_connected_events{};
    std::uint32_t sta_disconnected_events{};
    std::uint32_t sta_got_ip_events{};
    std::uint32_t get_sta_ap_info_calls{};
    // Monotonic call order, so tests can assert that configuration precedes
    // the driver start.
    std::uint32_t order{};
    std::uint32_t stop_order{};
    std::uint32_t set_mode_order{};
    std::uint32_t start_order{};
    std::uint32_t set_ap_config_order{};
    std::uint32_t set_station_config_order{};
    std::uint32_t set_storage_order{};
    std::uint32_t init_order{};
    std::uint32_t dhcpc_stop_order{};
    std::uint32_t dhcpc_start_order{};
    std::uint32_t set_station_ip_info_order{};
    std::uint32_t set_station_dns_info_order{};
    std::uint32_t connect_order{};

    wifi_mode_t mode = WIFI_MODE_NULL;
    wifi_storage_t storage = WIFI_STORAGE_FLASH;
    wifi_ap_config_t ap_config{};
    wifi_sta_config_t station_config{};
    esp_netif_ip_info_t ap_ip_info{};
    esp_netif_ip_info_t station_ip_info{};
    esp_netif_dns_info_t station_dns_info{};
    DriverState driver_state = DriverState::stopped;
    esp_netif_dhcp_status_t dhcps_status = ESP_NETIF_DHCP_STOPPED;
    esp_netif_dhcp_status_t station_dhcpc_status = ESP_NETIF_DHCP_INIT;
    bool initialized = false;
    bool ap_netif_up = false;
    bool station_netif_up = false;
    std::int8_t station_rssi = -57;
    std::array<std::uint8_t, 6> station_bssid{};
    std::uint8_t station_channel = 0;
    std::uint8_t station_disconnect_reason = 0;
    // Failure injection for the abort cases: each makes the matching call fail
    // without changing the stub's bookkeeping.
    bool init_fails = false;
    bool stop_fails = false;
    bool deinit_fails = false;
    bool disconnect_fails = false;
    bool set_config_fails = false;
    bool connect_fails = false;
    bool create_ap_netif_fails = false;
    bool create_station_netif_fails = false;
    bool get_ap_ip_info_fails = false;
    // Readiness failure injection: suppress the `AP_START` post, or deliver it
    // while leaving the DHCP server in `ESP_NETIF_DHCP_INIT`.
    bool suppress_ap_start_event = false;
    bool suppress_wifi_events = false;
    bool leave_dhcp_not_started = false;
};

void reset() noexcept;

// Inject a failure into the named driver call until `reset()` or
// `clear_failures()`.
void fail_init() noexcept;
void fail_stop() noexcept;
void fail_deinit() noexcept;
void fail_disconnect() noexcept;
void fail_set_config() noexcept;
void fail_connect() noexcept;
// Make the matching default-netif creator return null.
void fail_create_ap_netif() noexcept;
void fail_create_station_netif() noexcept;
// Make reading the AP's address fail.
void fail_get_ap_ip_info() noexcept;
// Do not post `WIFI_EVENT_AP_START` from `esp_wifi_start()`.
void suppress_ap_start_event() noexcept;
// Do not post any WiFi event; tests replay them through the wrapper hook.
void suppress_wifi_events() noexcept;
// Deliver `AP_START` but leave the DHCP server in `ESP_NETIF_DHCP_INIT`.
void leave_dhcp_not_started() noexcept;

// Run the default AP event handling synchronously, as the event task would.
// Test-only: the standalone death harness does not run the scheduler.
void deliver_ap_start() noexcept;
void deliver_ap_stop() noexcept;

// Drive the fake station link. `deliver_station_got_ip` also brings the
// station netif up and stores the address, so the wrapper's snapshot reads a
// consistent link, as it would on the chip.
void deliver_station_connected() noexcept;
void deliver_station_disconnected(std::uint8_t reason) noexcept;
void deliver_station_got_ip(std::uint8_t a, std::uint8_t b, std::uint8_t c,
                            std::uint8_t d) noexcept;
void set_station_rssi(std::int8_t rssi) noexcept;
void set_station_ap_info(std::array<std::uint8_t, 6> const& bssid,
                         std::uint8_t channel) noexcept;

// Clears the injected failures while keeping the observed call counters.
void clear_failures() noexcept;

[[nodiscard]] State const& state() noexcept;

}  // namespace thermo::wifi_stub
