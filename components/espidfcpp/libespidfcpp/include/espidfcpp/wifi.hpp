// ESP-IDF C++ wrapper for the WiFi radio (§3.2, §3.9). Drives one SoftAP and
// one station interface through the ESP-IDF WiFi driver; the caller owns the
// policy for when either interface should be up.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#include "esp_netif.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>
#include <expected>

#include "espidfcpp/wifi_types.hpp"

namespace thermo::espidfcpp {

// The WiFi radio: one ESP-IDF WiFi driver instance driving the SoftAP and the
// station interface.
//
// Construct it directly and call `init()` once before anything else. It is
// neither copyable nor movable: the netif and driver state is process-wide,
// so an address-stable instance is the supported configuration.
//
// The destructor owns everything `init()` created: it stops the driver,
// deinitializes it, and destroys the two default netifs. A teardown error is
// logged and aborts, because a destructor cannot report it. The process-wide
// `esp_netif` stack and default event loop are left installed.
class WifiRadio {
  public:
    WifiRadio() noexcept = default;

    WifiRadio(WifiRadio const&) = delete;
    WifiRadio(WifiRadio&&) = delete;
    ~WifiRadio() noexcept;
    WifiRadio& operator=(WifiRadio const&) = delete;
    WifiRadio& operator=(WifiRadio&&) = delete;

    // Initializes netif + the default event loop, creates the default AP and
    // station interfaces, and installs the WiFi driver. Idempotent; aborts
    // on error.
    void init() noexcept;

    // Configures and starts the SoftAP from `config`. If the AP is already
    // running it is stopped and restarted with the new configuration. A failed
    // start leaves the AP reported as stopped.
    [[nodiscard]] esp_err_t start_ap(AccessPointConfig const& config) noexcept;

    // Stops the SoftAP. Succeeds if the AP was not running. The station, if
    // running, is unaffected.
    [[nodiscard]] esp_err_t stop_ap() noexcept;

    // The SoftAP's IPv4 address as dotted-quad text once the AP is running.
    // Returns ESP_ERR_INVALID_STATE if the AP is not running, or the network
    // stack's error if the address cannot be read.
    [[nodiscard]] std::expected<Ipv4AddressText, esp_err_t> ap_ip_address()
        const noexcept;

    // Configures the station from `config` and starts it connecting. If the
    // station is already running it is disconnected and restarted with the
    // new configuration. An empty SSID is rejected with `ESP_ERR_INVALID_ARG`.
    // A failed start leaves the station reported as stopped.
    [[nodiscard]] esp_err_t start_station(StationConfig const& config) noexcept;

    // Disconnects and stops the station interface. Succeeds if it was not
    // running. The AP, if running, is unaffected.
    [[nodiscard]] esp_err_t stop_station() noexcept;

    // Are we currently connected and acting as a station?
    [[nodiscard]] constexpr bool is_station_active_() const noexcept
    {
        return station_enabled_ == InterfaceState::active;
    }

  private:
    enum class InterfaceState : std::uint8_t { inactive = 0, active };

    // Starts/updates the driver for the enabled interfaces, or stops it when
    // none are enabled.
    [[nodiscard]] esp_err_t apply_interfaces() noexcept;

    InterfaceState initialized_{InterfaceState::inactive};
    InterfaceState ap_enabled_{InterfaceState::inactive};
    InterfaceState station_enabled_{InterfaceState::inactive};
    esp_netif_t* ap_netif_{nullptr};
    esp_netif_t* station_netif_{nullptr};
};

}  // namespace thermo::espidfcpp
