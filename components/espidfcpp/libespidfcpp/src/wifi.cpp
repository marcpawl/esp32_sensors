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

#include "espidfcpp/task.hpp"

namespace thermo::espidfcpp {
namespace {

constexpr const char* kTag = "wifi";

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
    // An intentional teardown must never look like a dead AP.
    disarm_ap_monitor();
    if (event_handler_registered_) {
        esp_err_t const err = esp_event_handler_unregister(
            WIFI_EVENT, ESP_EVENT_ANY_ID, &WifiRadio::wifi_event_handler);
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "WiFi event handler unregister failed: %s",
                     esp_err_to_name(err));
            assert(false && "the WiFi event handler could not be removed");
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
        if (!event_handler_registered_) {
            err = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                             &WifiRadio::wifi_event_handler,
                                             this);
            if (err != ESP_OK) {
                ESP_LOGE(kTag, "WiFi event handler register failed: %s",
                         esp_err_to_name(err));
                abort();
            }
            event_handler_registered_ = true;
        }
        initialized_ = InterfaceState::active;
    }
}

void WifiRadio::wifi_event_handler(void* arg, const char* base,
                                   std::int32_t event_id, void* data) noexcept
{
    (void)base;
    (void)data;
    static_cast<WifiRadio*>(arg)->handle_wifi_event(event_id);
}

void WifiRadio::handle_wifi_event(std::int32_t event_id) noexcept
{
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
    }
}

void WifiRadio::handle_wifi_event_for_test(std::int32_t event_id) noexcept
{
    handle_wifi_event(event_id);
}

void WifiRadio::disarm_ap_monitor() noexcept
{
    ap_monitor_armed_.store(false, std::memory_order_release);
    ap_ready_.store(false, std::memory_order_release);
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
    esp_err_t err = apply_interfaces(std::nullopt, config,
                                     ap_enabled_ == InterfaceState::active);
    if (err != ESP_OK) {
        station_enabled_ = was_enabled;
        return err;
    }
    err = esp_wifi_disconnect();
    if (err != ESP_OK) {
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
    ESP_LOGI(kTag, "station connecting to '%s'", config.ssid.data());
    return ESP_OK;
}

esp_err_t WifiRadio::stop_station() noexcept
{
    if (initialized_ == InterfaceState::inactive) {
        return ESP_ERR_INVALID_STATE;
    }
    if (station_enabled_ == InterfaceState::active) {
        esp_err_t err = esp_wifi_disconnect();
        if (err != ESP_OK) {
            ESP_LOGE(kTag, "station disconnect failed: %s",
                     esp_err_to_name(err));
            assert(false && "the station could not be disconnected");
            std::abort();
        }
        station_enabled_ = InterfaceState::inactive;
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
