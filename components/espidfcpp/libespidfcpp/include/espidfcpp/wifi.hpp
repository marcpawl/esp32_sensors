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

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>

#include "espidfcpp/handle.hpp"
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

    // Enables the station interface without connecting it. Configure mode uses
    // this so the driver already runs as APSTA before any credentials are
    // tested: an empty station config then leaves the interface idle instead
    // of requiring a later mode change that would drop the AP. Succeeds if the
    // station is already enabled.
    [[nodiscard]] esp_err_t enable_station() noexcept;

    // Applies `config` and starts connecting without stopping the driver, so
    // the SoftAP and any attached browser stay up. Requires the station
    // interface to be enabled. The driver reports the deliberate pre-connect
    // disconnect as `WIFI_REASON_ASSOC_LEAVE`, which is not a dropout.
    [[nodiscard]] esp_err_t reconfigure_station(
        StationConfig const& config) noexcept;

    // Disconnects and stops the station interface. Succeeds if it was not
    // running. The AP, if running, is unaffected.
    [[nodiscard]] esp_err_t stop_station() noexcept;

    // Blocks until the station is connected and holds an IPv4 address, polling
    // every 50 ms up to `timeout`. Returns:
    //   ESP_OK                — connected;
    //   ESP_ERR_TIMEOUT       — the deadline passed first;
    //   ESP_ERR_INVALID_STATE — the radio was never initialized.
    // Unlike `wait_until_ap_ready()` this never asserts or aborts: a missing
    // access point is a normal outcome for a station. A zero timeout checks
    // once without delaying. Do not call it from the WiFi event task, which
    // must run for the link to come up.
    [[nodiscard]] esp_err_t wait_until_station_ready(
        std::chrono::milliseconds timeout = std::chrono::seconds{15}) noexcept;

    // Blocks until the SoftAP is genuinely ready: `WIFI_EVENT_AP_START` has
    // been observed, `esp_netif_is_netif_up()` is true for the AP netif, and
    // the DHCP server reports `ESP_NETIF_DHCP_STARTED`. The predicate must stay
    // true for a 100 ms settle window, so a stale `AP_START` from a driver
    // restart is not mistaken for the final start.
    //
    // Polls every 50 ms up to `timeout`, then logs and aborts. A zero timeout
    // checks once without delaying. Call it after the last driver start and
    // never from the WiFi event task: that task must run for the predicate to
    // become true. Once the settle window confirms the final start, the
    // liveness monitor's transition guard is cleared; until then an `AP_STOP`
    // is treated as part of the intentional restart.
    void wait_until_ap_ready(
        std::chrono::milliseconds timeout = std::chrono::seconds{5}) noexcept;

    // Stops monitoring the SoftAP without touching the driver. `stop_ap()`,
    // the destructor, and every Configure-mode reboot path call this so an
    // intentional `AP_STOP` is not mistaken for a failure. Readiness is
    // cleared too, so a caller cannot return from the wait on a disarmed AP.
    //
    // The monitor is event-driven: `AP_START` arms it, and `AP_STOP` while the
    // AP was ready and no intentional driver transition is in progress aborts.
    // An intentional stop raises the transition flag; the readiness wait
    // clears it after the settle window, and a mode without an AP clears it
    // immediately. A start that fails before `AP_START` leaves the AP down
    // without an `AP_STOP`; the readiness wait is the backstop for that path,
    // not the monitor.
    void disarm_ap_monitor() noexcept;

    // Test-only: replay one WiFi event synchronously. The standalone death
    // tests do not run the FreeRTOS scheduler, so a posted event never reaches
    // the handler; this method shares the handler's logic without the queue.
    // `reason` is used by `WIFI_EVENT_STA_DISCONNECTED` and ignored otherwise.
    void handle_wifi_event_for_test(std::int32_t event_id,
                                    std::uint8_t reason = 0) noexcept;

    // Test-only: replay a got-IP event with the given dotted quad.
    void handle_ip_event_for_test(std::uint8_t a, std::uint8_t b,
                                  std::uint8_t c, std::uint8_t d) noexcept;

    // Test-only: run one reconnect step at `now_ms` and return the deadline
    // the policy is waiting for. The chip drives the same step from a task
    // using the monotonic clock; the host suites call it directly so they
    // never sleep.
    void service_station_retry_for_test(std::uint32_t now_ms) noexcept;
    [[nodiscard]] std::uint32_t station_retry_deadline_ms_for_test()
        const noexcept;

    // Number of reconnect attempts issued since the last got-IP, and the delay
    // before the next one.
    [[nodiscard]] std::uint32_t station_retry_attempts() const noexcept;
    [[nodiscard]] std::chrono::milliseconds station_retry_delay()
        const noexcept;

    // The station's current link state, IPv4 address, RSSI, and last
    // disconnect reason. Safe to call from any task.
    [[nodiscard]] StationSnapshot station_snapshot() const noexcept;

    // True when the station is down because its last association attempt
    // reported `WIFI_REASON_NO_AP_FOUND`.
    [[nodiscard]] bool station_ap_not_found() const noexcept;

    // The BSSID and channel of the access point the station is associated
    // with, for caching a faster reconnect. Returns `std::nullopt` when the
    // station is not associated or the radio was never initialized.
    [[nodiscard]] std::optional<CachedAp> connected_ap_info() const noexcept;

    // Are we currently connected and acting as a station?
    [[nodiscard]] constexpr bool is_station_active_() const noexcept
    {
        return station_enabled_ == InterfaceState::active;
    }

  private:
    enum class InterfaceState : std::uint8_t { inactive = 0, active };

    // Starts/updates the driver for the enabled interfaces, or stops it when
    // none are enabled. The optional configurations are applied before the
    // driver starts, so the first start already uses the requested SSID and
    // credentials.
    [[nodiscard]] esp_err_t apply_interfaces(
        std::optional<AccessPointConfig> const& access_point,
        std::optional<StationConfig> const& station,
        bool access_point_was_running) noexcept;

    // The esp_event callback and the test-only replay path both land here.
    void handle_wifi_event(char const* base, std::int32_t event_id,
                           void* data) noexcept;
    // Records a successful DHCP result for the current driver epoch.
    void station_got_ip(std::uint32_t packed_ip) noexcept;
    // Arms the backoff for an unexpected disconnect, keeping any progression
    // already in flight.
    void schedule_station_retry(std::uint32_t now_ms) noexcept;
    // Cancels a pending retry (got-IP or an explicit station transition).
    void clear_station_retry() noexcept;
    // One backoff step: connects when `now_ms` reaches the deadline.
    void service_station_retry(std::uint32_t now_ms) noexcept;
    [[nodiscard]] static std::uint32_t monotonic_ms() noexcept;
    static void retry_task_entry(void* arg) noexcept;
    [[noreturn]] void retry_run() noexcept;
    // `base` is `esp_event_base_t` (a `const char*`); spelling it directly
    // avoids making every consumer of this public header include esp_event.h.
    static void wifi_event_handler(void* arg, const char* base,
                                   std::int32_t event_id, void* data) noexcept;

    InterfaceState initialized_{InterfaceState::inactive};
    InterfaceState ap_enabled_{InterfaceState::inactive};
    InterfaceState station_enabled_{InterfaceState::inactive};
    esp_netif_t* ap_netif_{nullptr};
    esp_netif_t* station_netif_{nullptr};
    // `ap_ready_`: `AP_START` observed. `ap_transition_`: an intentional
    // driver stop is in progress, so a following `AP_STOP` is expected.
    // `ap_monitor_armed_`: an `AP_STOP` while ready is a failure.
    std::atomic<bool> ap_ready_{false};
    std::atomic<bool> ap_transition_{false};
    std::atomic<bool> ap_monitor_armed_{false};
    // Station link state. `station_epoch_` advances every time the driver is
    // restarted, so a `connected` result from an earlier session is never
    // reported as current. `station_ip_` packs the four octets and is zero
    // until DHCP completes.
    std::atomic<StationStatus> station_status_{StationStatus::down};
    std::atomic<std::uint32_t> station_epoch_{0};
    std::atomic<std::uint32_t> station_connected_epoch_{0};
    std::atomic<std::uint32_t> station_ip_{0};
    std::atomic<std::uint8_t> station_disconnect_reason_{0};
    // Reconnect backoff. `0` attempts and delay mean "nothing pending"; the
    // deadline is a monotonic millisecond count and wraps safely with the
    // unsigned comparison in `service_station_retry()`.
    std::atomic<bool> station_retry_pending_{false};
    std::atomic<std::uint32_t> station_retry_attempts_{0};
    std::atomic<std::uint32_t> station_retry_delay_ms_{0};
    std::atomic<std::uint32_t> station_retry_deadline_ms_{0};
    espidfcpp::UniqueTaskHandle retry_task_{};
    bool event_handler_registered_{false};
};

}  // namespace thermo::espidfcpp
