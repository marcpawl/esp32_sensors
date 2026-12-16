// ESP-IDF WiFi radio implementation. Drives the ESP-IDF WiFi driver through
// a fixed sequence: stop the driver, set the mode for the enabled interfaces,
// restart it, then apply the pending interface configuration (and connect the
// station). Destruction reverses the sequence: stop the driver, deinitialize
// it, then destroy the default netifs.
#include "espidfcpp/wifi.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_ip_addr.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstring>
#include <string_view>

#include "espidfcpp/task.hpp"

namespace thermo::espidfcpp {
namespace {

constexpr const char* kTag = "wifi";

// Reconnect backoff: start at one second and double until the cap. The retry
// task wakes at most once per poll slice, so a deadline is serviced promptly
// without a timer per attempt.
constexpr std::uint32_t kInitialStationRetryMs = 1000;
constexpr std::uint32_t kMaxStationRetryMs = 30'000;
constexpr std::uint32_t kStationRetryPollMs = 1000;

// The vocabulary buffers must hold the driver's fields (plus the NUL for the
// SSID), or the copies below would truncate.
static_assert(AccessPointConfig{}.ssid.capacity() >=
              sizeof(wifi_ap_config_t{}.ssid));
static_assert(AccessPointConfig{}.password.capacity() >=
              sizeof(wifi_ap_config_t{}.password));
static_assert(StationConfig{}.ssid.capacity() >=
              sizeof(wifi_sta_config_t{}.ssid));
static_assert(StationConfig{}.password.capacity() >=
              sizeof(wifi_sta_config_t{}.password));

bool g_stack_initialized = false;

// The SoftAP's fixed network. Its DHCP server hands out addresses from this
// subnet, so clients always land on 172.168.99.x.
constexpr std::uint8_t kApAddressLastOctet = 1;

// Points the AP netif at its static address. The DHCP server must be stopped
// before the address can be changed and is restarted on the new subnet.
[[nodiscard]] esp_err_t configure_ap_address(esp_netif_t* netif) noexcept
{
    esp_err_t err = esp_netif_dhcps_stop(netif);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        return err;
    }
    esp_netif_ip_info_t ip{};
    ip.ip.addr = ESP_IP4TOADDR(172, 168, 99, kApAddressLastOctet);
    ip.gw.addr = ESP_IP4TOADDR(172, 168, 99, kApAddressLastOctet);
    ip.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
    err = esp_netif_set_ip_info(netif, &ip);
    if (err != ESP_OK) {
        return err;
    }
    return esp_netif_dhcps_start(netif);
}

[[nodiscard]] constexpr esp_ip4_addr_t make_ipv4(
    Ipv4Octets const& octets) noexcept
{
    esp_ip4_addr_t address{};
    address.addr = ESP_IP4TOADDR(octets[0], octets[1], octets[2], octets[3]);
    return address;
}

// Applies the station's addressing choice to its netif before the driver
// connects. Static addressing stops the DHCP client and installs the address
// and DNS server; DHCP (re)starts the client and leaves any static address
// alone. An invalid dotted quad is rejected before touching the netif.
[[nodiscard]] esp_err_t apply_station_addressing(
    esp_netif_t* netif, StationAddressing const& addressing) noexcept
{
    if (netif == nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    if (addressing.mode == AddressingMode::static_ip) {
        auto const view = [](Ipv4AddressText const& text) noexcept {
            return std::string_view{text.data(), text.size()};
        };
        std::optional<Ipv4Octets> const ip =
            parse_ipv4_address(view(addressing.ip));
        std::optional<Ipv4Octets> const gateway =
            parse_ipv4_address(view(addressing.gateway));
        std::optional<Ipv4Octets> const netmask =
            parse_ipv4_address(view(addressing.netmask));
        std::optional<Ipv4Octets> const dns =
            parse_ipv4_address(view(addressing.dns));
        if (!ip.has_value() || !gateway.has_value() || !netmask.has_value() ||
            !dns.has_value()) {
            return ESP_ERR_INVALID_ARG;
        }

        esp_err_t err = esp_netif_dhcpc_stop(netif);
        if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
            return err;
        }
        esp_netif_ip_info_t ip_info{};
        ip_info.ip = make_ipv4(*ip);
        ip_info.gw = make_ipv4(*gateway);
        ip_info.netmask = make_ipv4(*netmask);
        err = esp_netif_set_ip_info(netif, &ip_info);
        if (err != ESP_OK) {
            return err;
        }
        esp_netif_dns_info_t dns_info{};
        dns_info.ip.type = ESP_IPADDR_TYPE_V4;
        dns_info.ip.u_addr.ip4 = make_ipv4(*dns);
        return esp_netif_set_dns_info(netif, ESP_NETIF_DNS_MAIN, &dns_info);
    }

    esp_err_t const err = esp_netif_dhcpc_start(netif);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) {
        return err;
    }
    return ESP_OK;
}

[[nodiscard]] constexpr wifi_auth_mode_t ap_auth_mode(
    AccessPointConfig const& config) noexcept
{
    return config.password[0] == '\0' ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
}

// Fills the driver's AP configuration from the wrapper's description.
void make_ap_config(AccessPointConfig const& config,
                    wifi_config_t& out) noexcept
{
    out = {};
    std::strncpy(reinterpret_cast<char*>(out.ap.ssid), config.ssid.data(),
                 sizeof(out.ap.ssid) - 1);
    out.ap.ssid_len =
        static_cast<std::uint8_t>(std::strlen(config.ssid.data()));
    std::strncpy(reinterpret_cast<char*>(out.ap.password),
                 config.password.data(), sizeof(out.ap.password) - 1);
    out.ap.authmode = ap_auth_mode(config);
    out.ap.channel = config.channel;
    out.ap.max_connection = config.max_connections;
    out.ap.ssid_hidden = config.visibility == SsidVisibility::hidden ? 1 : 0;
}

// Fills the driver's station configuration from the wrapper's description.
// The scan threshold is left unset so the driver infers the weakest acceptable
// auth mode from the password.
void make_station_config(StationConfig const& config,
                         wifi_config_t& out) noexcept
{
    out = {};
    std::strncpy(reinterpret_cast<char*>(out.sta.ssid), config.ssid.data(),
                 sizeof(out.sta.ssid) - 1);
    std::strncpy(reinterpret_cast<char*>(out.sta.password),
                 config.password.data(), sizeof(out.sta.password) - 1);
    if (config.cached_ap.valid) {
        out.sta.bssid_set = 1;
        std::memcpy(out.sta.bssid, config.cached_ap.bssid.data(), kBssidLength);
        out.sta.channel = config.cached_ap.channel;
    }
}

// Packs the four address octets into one value, so the snapshot can publish
// the address with a single atomic store.
[[nodiscard]] std::uint32_t pack_ipv4(esp_ip4_addr_t address) noexcept
{
    return (static_cast<std::uint32_t>(esp_ip4_addr1(&address)) << 24U) |
           (static_cast<std::uint32_t>(esp_ip4_addr2(&address)) << 16U) |
           (static_cast<std::uint32_t>(esp_ip4_addr3(&address)) << 8U) |
           static_cast<std::uint32_t>(esp_ip4_addr4(&address));
}

// Stops the driver if it is running. A driver that was never started (or is
// already stopping) is not an error.
[[nodiscard]] esp_err_t stop_driver() noexcept
{
    esp_err_t const err = esp_wifi_stop();
    if (err == ESP_OK || err == ESP_ERR_WIFI_NOT_STARTED) {
        return ESP_OK;
    }
    return err;
}

// Releases a default netif created by `init()` and clears the handle. The
// ESP-IDF helper unregisters the driver's event handlers before destroying it.
void destroy_default_netif(esp_netif_t*& netif) noexcept
{
    if (netif == nullptr) {
        return;
    }
    esp_netif_destroy_default_wifi(netif);
    netif = nullptr;
}

}  // namespace

WifiRadio::~WifiRadio() noexcept
{
    // Delete the retry task before the driver it touches is torn down.
    retry_task_.reset();
    // An intentional teardown must never look like a dead AP.
    disarm_ap_monitor();
    if (event_handler_registered_) {
        esp_err_t err = esp_event_handler_unregister(
            WIFI_EVENT, ESP_EVENT_ANY_ID, &WifiRadio::wifi_event_handler);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "WiFi event handler unregister failed: %s",
                     esp_err_to_name(err));
            assert(false && "the WiFi event handler could not be removed");
            std::abort();
        }
        err = esp_event_handler_unregister(IP_EVENT, ESP_EVENT_ANY_ID,
                                           &WifiRadio::wifi_event_handler);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "IP event handler unregister failed: %s",
                     esp_err_to_name(err));
            assert(false && "the IP event handler could not be removed");
            std::abort();
        }
        event_handler_registered_ = false;
    }
    if (initialized_ == InterfaceState::active) {
        // One stop takes down both interfaces: the driver owns them, and the
        // per-interface stops would each restart it.
        esp_err_t err = stop_driver();
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "esp_wifi_stop failed: %s", esp_err_to_name(err));
            assert(false && "the WiFi driver could not be stopped");
            std::abort();
        }
        err = esp_wifi_deinit();
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "esp_wifi_deinit failed: %s", esp_err_to_name(err));
            assert(false && "the WiFi driver could not be deinitialized");
            std::abort();
        }
        initialized_ = InterfaceState::inactive;
    }
    // ESP-IDF destroys the default netifs after the driver is deinitialized.
    destroy_default_netif(ap_netif_);
    destroy_default_netif(station_netif_);
}

void WifiRadio::init() noexcept
{
    if (!g_stack_initialized) {
        esp_err_t err = esp_netif_init();
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "esp_netif_init failed: %s", esp_err_to_name(err));
            abort();
        }
        err = esp_event_loop_create_default();
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "event loop init failed: %s", esp_err_to_name(err));
            abort();
        }
        g_stack_initialized = true;
    }
    if (initialized_ == InterfaceState::inactive) {
        // Create each default interface once per instance, so a repeated
        // `init()` neither leaks it nor asks the driver for it twice.
        if (ap_netif_ == nullptr) {
            ap_netif_ = esp_netif_create_default_wifi_ap();
            if (ap_netif_ != nullptr) {
                esp_err_t const err = configure_ap_address(ap_netif_);
                if (err != ESP_OK) {
                    ESP_LOGE(kTag, "AP address config failed: %s",
                             esp_err_to_name(err));
                    abort();
                }
            }
        }
        if (station_netif_ == nullptr) {
            station_netif_ = esp_netif_create_default_wifi_sta();
        }
        if (ap_netif_ == nullptr || station_netif_ == nullptr) {
            ESP_LOGE(kTag, "failed to create default WiFi interfaces");
            abort();
        }
        wifi_init_config_t const init_config = WIFI_INIT_CONFIG_DEFAULT();
        esp_err_t err = esp_wifi_init(&init_config);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "esp_wifi_init failed: %s", esp_err_to_name(err));
            abort();
        }
        // Keep the credentials in RAM so the driver never writes a second
        // copy to NVS; a factory erase must remove every stored copy. The
        // driver requires this after esp_wifi_init().
        err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "esp_wifi_set_storage failed: %s",
                     esp_err_to_name(err));
            abort();
        }
        if (!event_handler_registered_) {
            err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                             &WifiRadio::wifi_event_handler,
                                             this);
            if (err != ESP_OK) {
                ESP_LOGE(kTag, "WiFi event handler register failed: %s",
                         esp_err_to_name(err));
                abort();
            }
            err = esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID,
                                             &WifiRadio::wifi_event_handler,
                                             this);
            if (err != ESP_OK) {
                ESP_LOGE(kTag, "IP event handler register failed: %s",
                         esp_err_to_name(err));
                abort();
            }
            event_handler_registered_ = true;
        }
#if !defined(CONFIG_IDF_TARGET_LINUX)
        // The host suites drive `service_station_retry()` with an explicit
        // clock instead of running a task, so their assertions are
        // deterministic and never sleep.
        if (retry_task_ == nullptr) {
            TaskHandle_t handle = nullptr;
            BaseType_t const created =
                xTaskCreate(&WifiRadio::retry_task_entry, "wifi_retry", 3072,
                            this, tskIDLE_PRIORITY + 4, &handle);
            if (created != pdPASS) {
                ESP_LOGE(kTag, "station retry task creation failed");
                abort();
            }
            retry_task_.reset(handle);
        }
#endif
        initialized_ = InterfaceState::active;
    }
}

void WifiRadio::wifi_event_handler(void* arg, const char* base,
                                   std::int32_t event_id, void* data) noexcept
{
    static_cast<WifiRadio*>(arg)->handle_wifi_event(base, event_id, data);
}

void WifiRadio::handle_wifi_event(char const* base, std::int32_t event_id,
                                  void* data) noexcept
{
    if (base == IP_EVENT) {
        if (event_id == IP_EVENT_STA_GOT_IP && data != nullptr) {
            auto const* const got_ip =
                static_cast<ip_event_got_ip_t const*>(data);
            station_got_ip(pack_ipv4(got_ip->ip_info.ip));
        }
        return;
    }
    if (base != WIFI_EVENT) {
        return;
    }

    if (event_id == WIFI_EVENT_AP_START) {
        // A start that arrives after the AP was intentionally disabled is a
        // leftover from the driver stop; it must not re-arm the monitor.
        if (ap_enabled_ != InterfaceState::active) {
            return;
        }
        ap_ready_.store(true, std::memory_order_release);
        ap_monitor_armed_.store(true, std::memory_order_release);
    } else if (event_id == WIFI_EVENT_AP_STOP) {
        bool const armed = ap_monitor_armed_.load(std::memory_order_acquire);
        bool const transition = ap_transition_.load(std::memory_order_acquire);
        bool const was_ready = ap_ready_.exchange(false);
        if (armed && was_ready && !transition) {
            ESP_LOGE(kTag, "SoftAP stopped unexpectedly");
            assert(false && "the SoftAP stopped unexpectedly");
            std::abort();
        }
    } else if (event_id == WIFI_EVENT_STA_START) {
        if (station_enabled_ == InterfaceState::active &&
            station_status_.load(std::memory_order_acquire) !=
                StationStatus::connected) {
            station_status_.store(StationStatus::connecting,
                                  std::memory_order_release);
        }
    } else if (event_id == WIFI_EVENT_STA_CONNECTED) {
        // Association precedes DHCP, so any address from an earlier link is
        // stale and the link is not usable until `GOT_IP` arrives.
        station_ip_.store(0, std::memory_order_release);
        station_status_.store(StationStatus::connecting,
                              std::memory_order_release);
    } else if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
        std::uint8_t reason = 0;
        if (data != nullptr) {
            reason =
                static_cast<wifi_event_sta_disconnected_t const*>(data)->reason;
        }
        station_connected_epoch_.store(0, std::memory_order_release);
        station_ip_.store(0, std::memory_order_release);
        if (reason == WIFI_REASON_ASSOC_LEAVE) {
            // `esp_wifi_disconnect()` reports a deliberate leave. The caller
            // is reconfiguring or restarting the station, so keep its
            // connecting state instead of reporting a dropout.
            return;
        }
        station_status_.store(StationStatus::down, std::memory_order_release);
        station_disconnect_reason_.store(reason, std::memory_order_release);
        schedule_station_retry(monotonic_ms());
    }
}

void WifiRadio::station_got_ip(std::uint32_t packed_ip) noexcept
{
    if (packed_ip == 0) {
        // An all-zero address is not a usable link; keep the station in the
        // connecting state rather than reporting a bogus connection.
        return;
    }
    std::uint32_t const epoch = station_epoch_.load(std::memory_order_acquire);
    station_ip_.store(packed_ip, std::memory_order_release);
    station_disconnect_reason_.store(0, std::memory_order_release);
    station_connected_epoch_.store(epoch, std::memory_order_release);
    station_status_.store(StationStatus::connected, std::memory_order_release);
    clear_station_retry();
}

StationSnapshot WifiRadio::station_snapshot() const noexcept
{
    StationSnapshot snapshot;
    std::uint32_t const epoch = station_epoch_.load(std::memory_order_acquire);
    StationStatus const status =
        station_status_.load(std::memory_order_acquire);
    std::uint32_t const packed_ip = station_ip_.load(std::memory_order_acquire);
    std::uint32_t const connected_epoch =
        station_connected_epoch_.load(std::memory_order_acquire);

    if (status == StationStatus::connected && connected_epoch == epoch &&
        packed_ip != 0) {
        snapshot.status = StationStatus::connected;
        snapshot.ip = format_ipv4_address(
            static_cast<std::uint8_t>((packed_ip >> 24U) & 0xFFU),
            static_cast<std::uint8_t>((packed_ip >> 16U) & 0xFFU),
            static_cast<std::uint8_t>((packed_ip >> 8U) & 0xFFU),
            static_cast<std::uint8_t>(packed_ip & 0xFFU));
        wifi_ap_record_t record{};
        if (esp_wifi_sta_get_ap_info(&record) == ESP_OK) {
            snapshot.received_signal_strength_indicator = record.rssi;
        }
    } else if (status == StationStatus::down) {
        snapshot.status = StationStatus::down;
        snapshot.disconnect_reason =
            station_disconnect_reason_.load(std::memory_order_acquire);
    } else {
        snapshot.status = StationStatus::connecting;
    }
    return snapshot;
}

bool WifiRadio::station_ap_not_found() const noexcept
{
    StationSnapshot const link = station_snapshot();
    return link.status == StationStatus::down &&
           link.disconnect_reason == WIFI_REASON_NO_AP_FOUND;
}

std::optional<CachedAp> WifiRadio::connected_ap_info() const noexcept
{
    if (initialized_ == InterfaceState::inactive) {
        return std::nullopt;
    }
    wifi_ap_record_t record{};
    if (esp_wifi_sta_get_ap_info(&record) != ESP_OK) {
        return std::nullopt;
    }
    CachedAp info;
    std::memcpy(info.bssid.data(), record.bssid, kBssidLength);
    info.channel = record.primary;
    info.valid = true;
    return info;
}

void WifiRadio::handle_wifi_event_for_test(std::int32_t event_id,
                                           std::uint8_t reason) noexcept
{
    wifi_event_sta_disconnected_t disconnected{};
    disconnected.reason = reason;
    void* const data = event_id == WIFI_EVENT_STA_DISCONNECTED
                           ? static_cast<void*>(&disconnected)
                           : nullptr;
    handle_wifi_event(WIFI_EVENT, event_id, data);
}

void WifiRadio::handle_ip_event_for_test(std::uint8_t a, std::uint8_t b,
                                         std::uint8_t c,
                                         std::uint8_t d) noexcept
{
    ip_event_got_ip_t got_ip{};
    got_ip.ip_info.ip.addr = ESP_IP4TOADDR(a, b, c, d);
    handle_wifi_event(IP_EVENT, IP_EVENT_STA_GOT_IP, &got_ip);
}

std::uint32_t WifiRadio::monotonic_ms() noexcept
{
    return static_cast<std::uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

void WifiRadio::schedule_station_retry(std::uint32_t now_ms) noexcept
{
    if (station_enabled_ != InterfaceState::active) {
        return;
    }
    // A failed reconnect attempt already advanced the delay; a fresh dropout
    // starts again from the first interval.
    if (!station_retry_pending_.load(std::memory_order_acquire)) {
        station_retry_attempts_.store(0, std::memory_order_release);
        station_retry_delay_ms_.store(kInitialStationRetryMs,
                                      std::memory_order_release);
    }
    std::uint32_t const delay =
        station_retry_delay_ms_.load(std::memory_order_acquire);
    station_retry_deadline_ms_.store(now_ms + delay, std::memory_order_release);
    station_retry_pending_.store(true, std::memory_order_release);
    if (retry_task_ != nullptr) {
        xTaskNotifyGive(retry_task_.get());
    }
}

void WifiRadio::clear_station_retry() noexcept
{
    station_retry_pending_.store(false, std::memory_order_release);
    station_retry_attempts_.store(0, std::memory_order_release);
    station_retry_delay_ms_.store(0, std::memory_order_release);
    station_retry_deadline_ms_.store(0, std::memory_order_release);
}

void WifiRadio::service_station_retry(std::uint32_t now_ms) noexcept
{
    if (!station_retry_pending_.load(std::memory_order_acquire)) {
        return;
    }
    if (station_enabled_ != InterfaceState::active) {
        clear_station_retry();
        return;
    }
    if (station_status_.load(std::memory_order_acquire) ==
        StationStatus::connected) {
        clear_station_retry();
        return;
    }
    std::uint32_t const deadline =
        station_retry_deadline_ms_.load(std::memory_order_acquire);
    // Unsigned subtraction makes the comparison correct across the 32-bit
    // monotonic wrap.
    if (static_cast<std::int32_t>(now_ms - deadline) < 0) {
        return;
    }

    esp_err_t const err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "station reconnect attempt failed: %s",
                 esp_err_to_name(err));
    }
    std::uint32_t const delay =
        station_retry_delay_ms_.load(std::memory_order_acquire);
    station_retry_attempts_.fetch_add(1, std::memory_order_acq_rel);
    station_retry_deadline_ms_.store(now_ms + delay, std::memory_order_release);
    std::uint32_t next_delay = delay * 2U;
    if (next_delay < delay || next_delay > kMaxStationRetryMs) {
        next_delay = kMaxStationRetryMs;
    }
    station_retry_delay_ms_.store(next_delay, std::memory_order_release);
    station_status_.store(StationStatus::connecting, std::memory_order_release);
}

void WifiRadio::service_station_retry_for_test(std::uint32_t now_ms) noexcept
{
    service_station_retry(now_ms);
}

std::uint32_t WifiRadio::station_retry_deadline_ms_for_test() const noexcept
{
    return station_retry_deadline_ms_.load(std::memory_order_acquire);
}

std::uint32_t WifiRadio::station_retry_attempts() const noexcept
{
    return station_retry_attempts_.load(std::memory_order_acquire);
}

std::chrono::milliseconds WifiRadio::station_retry_delay() const noexcept
{
    return std::chrono::milliseconds{
        station_retry_delay_ms_.load(std::memory_order_acquire)};
}

void WifiRadio::retry_task_entry(void* arg) noexcept
{
    static_cast<WifiRadio*>(arg)->retry_run();
}

[[noreturn]] void WifiRadio::retry_run() noexcept
{
    for (;;) {
        std::uint32_t const now = monotonic_ms();
        service_station_retry(now);
        std::uint32_t wait_ms = kStationRetryPollMs;
        if (station_retry_pending_.load(std::memory_order_acquire)) {
            std::uint32_t const deadline =
                station_retry_deadline_ms_.load(std::memory_order_acquire);
            std::uint32_t const remaining = deadline - now;
            wait_ms = remaining < kStationRetryPollMs ? remaining
                                                      : kStationRetryPollMs;
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms));
    }
}

void WifiRadio::disarm_ap_monitor() noexcept
{
    ap_monitor_armed_.store(false, std::memory_order_release);
    ap_ready_.store(false, std::memory_order_release);
}

esp_err_t WifiRadio::wait_until_station_ready(
    std::chrono::milliseconds timeout) noexcept
{
    if (initialized_ == InterfaceState::inactive) {
        return ESP_ERR_INVALID_STATE;
    }
    constexpr auto kPollInterval = std::chrono::milliseconds{50};
    std::chrono::steady_clock::time_point const deadline =
        std::chrono::steady_clock::now() + timeout;
    for (;;) {
        if (station_snapshot().status == StationStatus::connected) {
            return ESP_OK;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(kPollInterval);
    }
}

void WifiRadio::wait_until_ap_ready(std::chrono::milliseconds timeout) noexcept
{
    using Clock = std::chrono::steady_clock;
    constexpr auto kPollInterval = std::chrono::milliseconds{50};
    constexpr auto kSettleWindow = std::chrono::milliseconds{100};

    auto const ready = [this]() noexcept {
        if (!ap_ready_.load(std::memory_order_acquire)) {
            return false;
        }
        if (ap_netif_ == nullptr || !esp_netif_is_netif_up(ap_netif_)) {
            return false;
        }
        esp_netif_dhcp_status_t status = ESP_NETIF_DHCP_STOPPED;
        if (esp_netif_dhcps_get_status(ap_netif_, &status) != ESP_OK) {
            return false;
        }
        return status == ESP_NETIF_DHCP_STARTED;
    };

    Clock::time_point const deadline = Clock::now() + timeout;
    Clock::time_point ready_since{};
    bool was_ready = false;
    for (;;) {
        Clock::time_point const now = Clock::now();
        if (ready()) {
            if (!was_ready) {
                was_ready = true;
                ready_since = now;
            }
            if (now - ready_since >= kSettleWindow) {
                // The restart is over: an AP stop from here on is unexpected.
                ap_transition_.store(false, std::memory_order_release);
                return;
            }
        } else {
            was_ready = false;
        }
        if (now >= deadline) {
            break;
        }
        vTaskDelay(kPollInterval);
    }

    ESP_LOGE(kTag, "SoftAP did not become ready within %d ms",
             static_cast<int>(timeout.count()));
    assert(false && "the SoftAP did not become ready");
    std::abort();
}

esp_err_t WifiRadio::start_ap(AccessPointConfig const& config) noexcept
{
    if (initialized_ == InterfaceState::inactive) {
        return ESP_ERR_INVALID_STATE;
    }
    // Claim the interface only for the duration of the attempt: a failure
    // leaves it reported as stopped, so the next call's mode never counts an
    // AP that did not come up.
    InterfaceState const was_enabled = ap_enabled_;
    ap_enabled_ = InterfaceState::active;
    esp_err_t const err = apply_interfaces(
        config, std::nullopt, was_enabled == InterfaceState::active);
    if (err != ESP_OK) {
        ap_enabled_ = was_enabled;
        return err;
    }
    ESP_LOGI(kTag, "SoftAP '%s' started", config.ssid.data());
    return ESP_OK;
}

std::expected<Ipv4AddressText, esp_err_t> WifiRadio::ap_ip_address()
    const noexcept
{
    if (ap_enabled_ != InterfaceState::active || ap_netif_ == nullptr) {
        return std::unexpected(ESP_ERR_INVALID_STATE);
    }
    esp_netif_ip_info_t ip{};
    esp_err_t const err = esp_netif_get_ip_info(ap_netif_, &ip);
    if (err != ESP_OK) {
        return std::unexpected(err);
    }
    return format_ipv4_address(esp_ip4_addr1(&ip.ip), esp_ip4_addr2(&ip.ip),
                               esp_ip4_addr3(&ip.ip), esp_ip4_addr4(&ip.ip));
}

esp_err_t WifiRadio::stop_ap() noexcept
{
    if (initialized_ == InterfaceState::inactive) {
        return ESP_ERR_INVALID_STATE;
    }
    if (ap_enabled_ == InterfaceState::active) {
        disarm_ap_monitor();
        ap_enabled_ = InterfaceState::inactive;
        esp_err_t const err = apply_interfaces(
            std::nullopt, std::nullopt, /*access_point_was_running=*/false);
        if (err != ESP_OK) {
            return err;
        }
        ESP_LOGI(kTag, "SoftAP stopped");
    }
    return ESP_OK;
}

esp_err_t WifiRadio::start_station(StationConfig const& config) noexcept
{
    if (initialized_ == InterfaceState::inactive) {
        return ESP_ERR_INVALID_STATE;
    }
    if (config.ssid_presence() == SsidPresence::absent) {
        return ESP_ERR_INVALID_ARG;
    }
    // Claim the interface only for the duration of the attempt: every failure
    // below rolls the flag back as well as returning the error.
    InterfaceState const was_enabled = station_enabled_;
    station_enabled_ = InterfaceState::active;
    esp_err_t err = apply_station_addressing(station_netif_, config.addressing);
    if (err == ESP_OK) {
        err = apply_interfaces(std::nullopt, config,
                               ap_enabled_ == InterfaceState::active);
    }
    if (err != ESP_OK) {
        station_enabled_ = was_enabled;
        return err;
    }
    err = esp_wifi_disconnect();
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_CONNECT) {
        ESP_LOGE(kTag, "station disconnect failed: %s", esp_err_to_name(err));
        assert(false && "the station could not be disconnected");
        std::abort();
    }
    err = esp_wifi_connect();
    if (err != ESP_OK) {
        station_enabled_ = was_enabled;
        ESP_LOGE(kTag, "station connect failed: %s", esp_err_to_name(err));
        return err;
    }
    station_disconnect_reason_.store(0, std::memory_order_release);
    station_status_.store(StationStatus::connecting, std::memory_order_release);
    clear_station_retry();
    ESP_LOGI(kTag, "station connecting to '%s'", config.ssid.data());
    return ESP_OK;
}

esp_err_t WifiRadio::enable_station() noexcept
{
    if (initialized_ == InterfaceState::inactive) {
        return ESP_ERR_INVALID_STATE;
    }
    if (station_enabled_ == InterfaceState::active) {
        return ESP_OK;
    }
    InterfaceState const was_enabled = station_enabled_;
    station_enabled_ = InterfaceState::active;
    esp_err_t const err = apply_interfaces(
        std::nullopt, std::nullopt, ap_enabled_ == InterfaceState::active);
    if (err != ESP_OK) {
        station_enabled_ = was_enabled;
        return err;
    }
    return ESP_OK;
}

esp_err_t WifiRadio::reconfigure_station(StationConfig const& config) noexcept
{
    if (initialized_ == InterfaceState::inactive) {
        return ESP_ERR_INVALID_STATE;
    }
    if (config.ssid_presence() == SsidPresence::absent) {
        return ESP_ERR_INVALID_ARG;
    }
    if (station_enabled_ != InterfaceState::active) {
        return ESP_ERR_INVALID_STATE;
    }

    // The driver is already running in APSTA, so only the station config and
    // its connection change; the AP is left untouched.
    esp_err_t err = apply_station_addressing(station_netif_, config.addressing);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "station addressing failed: %s", esp_err_to_name(err));
        return err;
    }
    clear_station_retry();
    wifi_config_t wifi_config;
    make_station_config(config, wifi_config);
    err = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "station config failed: %s", esp_err_to_name(err));
        return err;
    }
    station_connected_epoch_.store(0, std::memory_order_release);
    station_ip_.store(0, std::memory_order_release);
    station_disconnect_reason_.store(0, std::memory_order_release);
    station_status_.store(StationStatus::connecting, std::memory_order_release);

    err = esp_wifi_disconnect();
    if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_CONNECT) {
        station_status_.store(StationStatus::down, std::memory_order_release);
        ESP_LOGE(kTag, "station disconnect failed: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_wifi_connect();
    if (err != ESP_OK) {
        station_status_.store(StationStatus::down, std::memory_order_release);
        ESP_LOGE(kTag, "station connect failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(kTag, "station reconnecting to '%s'", config.ssid.data());
    return ESP_OK;
}

esp_err_t WifiRadio::stop_station() noexcept
{
    if (initialized_ == InterfaceState::inactive) {
        return ESP_ERR_INVALID_STATE;
    }
    if (station_enabled_ == InterfaceState::active) {
        esp_err_t err = esp_wifi_disconnect();
        if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_CONNECT) {
            ESP_LOGE(kTag, "station disconnect failed: %s",
                     esp_err_to_name(err));
            assert(false && "the station could not be disconnected");
            std::abort();
        }
        station_enabled_ = InterfaceState::inactive;
        clear_station_retry();
        err = apply_interfaces(std::nullopt, std::nullopt,
                               ap_enabled_ == InterfaceState::active);
        if (err != ESP_OK) {
            return err;
        }
        ESP_LOGI(kTag, "station stopped");
    }
    return ESP_OK;
}

esp_err_t WifiRadio::apply_interfaces(
    std::optional<AccessPointConfig> const& access_point,
    std::optional<StationConfig> const& station,
    bool access_point_was_running) noexcept
{
    // Every interface change stops the driver, so any earlier readiness is
    // stale. Only a fresh `AP_START` may set this again. If the AP was running,
    // the stop that follows is intentional, and the following `AP_STOP` must
    // not trip the monitor. The transition stays set until the readiness wait
    // confirms the settled AP, because a stale `AP_START` cannot be told apart
    // from the final one when it arrives.
    ap_ready_.store(false, std::memory_order_release);
    ap_transition_.store(access_point_was_running, std::memory_order_release);
    // The driver restart also tears down any station link. Advancing the epoch
    // makes a `connected` result from the previous session stale, so it can
    // never be reported as current.
    station_epoch_.fetch_add(1, std::memory_order_acq_rel);
    station_status_.store(StationStatus::down, std::memory_order_release);
    station_connected_epoch_.store(0, std::memory_order_release);
    station_ip_.store(0, std::memory_order_release);
    station_disconnect_reason_.store(0, std::memory_order_release);
    // The driver only accepts a mode change while stopped.
    esp_err_t err = stop_driver();
    if (err != ESP_OK) {
        ap_transition_.store(false, std::memory_order_release);
        ESP_LOGE(kTag, "esp_wifi_stop failed: %s", esp_err_to_name(err));
        return err;
    }

    // WIFI_MODE_NULL runs no interface: an idle radio draws no WiFi power.
    wifi_mode_t mode = WIFI_MODE_NULL;
    if (ap_enabled_ == InterfaceState::active &&
        station_enabled_ == InterfaceState::active) {
        mode = WIFI_MODE_APSTA;
    } else if (ap_enabled_ == InterfaceState::active) {
        mode = WIFI_MODE_AP;
    } else if (station_enabled_ == InterfaceState::active) {
        mode = WIFI_MODE_STA;
    }
    err = esp_wifi_set_mode(mode);
    if (err != ESP_OK) {
        ap_transition_.store(false, std::memory_order_release);
        ESP_LOGE(kTag, "esp_wifi_set_mode failed: %s", esp_err_to_name(err));
        return err;
    }
    if (mode != WIFI_MODE_AP && mode != WIFI_MODE_APSTA) {
        // No AP start will follow to clear the transition.
        ap_transition_.store(false, std::memory_order_release);
    }
    if (mode == WIFI_MODE_NULL) {
        return ESP_OK;
    }

    // Configure while the driver is stopped, so the first start already runs
    // with the requested SSID, credentials, and channel. Setting the config
    // after the start would briefly run the AP with the previous/default one.
    if (access_point.has_value()) {
        wifi_config_t wifi_config;
        make_ap_config(*access_point, wifi_config);
        err = esp_wifi_set_config(WIFI_IF_AP, &wifi_config);
        if (err != ESP_OK) {
            ap_transition_.store(false, std::memory_order_release);
            ESP_LOGE(kTag, "AP config failed: %s", esp_err_to_name(err));
            return err;
        }
    }
    if (station.has_value()) {
        wifi_config_t wifi_config;
        make_station_config(*station, wifi_config);
        err = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
        if (err != ESP_OK) {
            ap_transition_.store(false, std::memory_order_release);
            ESP_LOGE(kTag, "station config failed: %s", esp_err_to_name(err));
            return err;
        }
    }

    err = esp_wifi_start();
    if (err != ESP_OK) {
        ap_transition_.store(false, std::memory_order_release);
        ESP_LOGE(kTag, "esp_wifi_start failed: %s", esp_err_to_name(err));
        return err;
    }
    return ESP_OK;
}

}  // namespace thermo::espidfcpp
