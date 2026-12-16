// Software implementation of the ESP-IDF WiFi driver calls used by
// `espidfcpp::WifiRadio` on the linux target.
#include "hal_stub/esp_wifi_stub.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi_default.h"
#pragma GCC diagnostic pop

// NOLINTEND

#include <cstring>

namespace thermo::wifi_stub {
namespace {

constexpr char kTag[] = "wifi_stub";

State& mutable_state() noexcept
{
    static State state{};
    return state;
}

char ap_netif{};
char station_netif{};

// The default netif handler ESP-IDF installs when the AP interface is
// created: it brings the netif up and starts DHCP on AP_START, and reverses
// both on AP_STOP.
void apply_ap_start() noexcept
{
    State& state = mutable_state();
    state.ap_netif_up = true;
    state.dhcps_status = state.leave_dhcp_not_started ? ESP_NETIF_DHCP_INIT
                                                      : ESP_NETIF_DHCP_STARTED;
    ++state.ap_start_events;
}

void apply_ap_stop() noexcept
{
    State& state = mutable_state();
    state.ap_netif_up = false;
    state.dhcps_status = ESP_NETIF_DHCP_STOPPED;
    ++state.ap_stop_events;
}

void stub_wifi_event_handler(void* arg, esp_event_base_t base,
                             std::int32_t event_id, void* data) noexcept
{
    (void)arg;
    (void)base;
    (void)data;
    if (event_id == WIFI_EVENT_AP_START) {
        apply_ap_start();
    } else if (event_id == WIFI_EVENT_AP_STOP) {
        apply_ap_stop();
    }
}

void post_wifi_event(std::int32_t event_id) noexcept
{
    State const& state = mutable_state();
    if (state.suppress_wifi_events ||
        (state.suppress_ap_start_event && event_id == WIFI_EVENT_AP_START)) {
        return;
    }
    esp_err_t const err = esp_event_post(WIFI_EVENT, event_id, nullptr, 0, 0);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "could not post WiFi event %d: %s",
                 static_cast<int>(event_id), esp_err_to_name(err));
    }
}

}  // namespace

void deliver_ap_start() noexcept
{
    apply_ap_start();
}

void deliver_ap_stop() noexcept
{
    apply_ap_stop();
}

void deliver_station_connected() noexcept
{
    ++mutable_state().sta_connected_events;
}

void deliver_station_disconnected(std::uint8_t reason) noexcept
{
    State& state = mutable_state();
    ++state.sta_disconnected_events;
    state.station_netif_up = false;
    state.station_ip_info = {};
    state.station_disconnect_reason = reason;
}

void deliver_station_got_ip(std::uint8_t a, std::uint8_t b, std::uint8_t c,
                            std::uint8_t d) noexcept
{
    State& state = mutable_state();
    ++state.sta_got_ip_events;
    state.station_netif_up = true;
    state.station_ip_info = {};
    state.station_ip_info.ip.addr = ESP_IP4TOADDR(a, b, c, d);
}

void set_station_rssi(std::int8_t rssi) noexcept
{
    mutable_state().station_rssi = rssi;
}

void set_station_ap_info(std::array<std::uint8_t, 6> const& bssid,
                         std::uint8_t channel) noexcept
{
    State& state = mutable_state();
    state.station_bssid = bssid;
    state.station_channel = channel;
}

void reset() noexcept
{
    mutable_state() = State{};
}

State const& state() noexcept
{
    return mutable_state();
}

void fail_init() noexcept
{
    mutable_state().init_fails = true;
}

void fail_stop() noexcept
{
    mutable_state().stop_fails = true;
}

void fail_deinit() noexcept
{
    mutable_state().deinit_fails = true;
}

void fail_disconnect() noexcept
{
    mutable_state().disconnect_fails = true;
}

void fail_set_config() noexcept
{
    mutable_state().set_config_fails = true;
}

void fail_connect() noexcept
{
    mutable_state().connect_fails = true;
}

void fail_create_ap_netif() noexcept
{
    mutable_state().create_ap_netif_fails = true;
}

void fail_create_station_netif() noexcept
{
    mutable_state().create_station_netif_fails = true;
}

void fail_get_ap_ip_info() noexcept
{
    mutable_state().get_ap_ip_info_fails = true;
}

void suppress_ap_start_event() noexcept
{
    mutable_state().suppress_ap_start_event = true;
}

void suppress_wifi_events() noexcept
{
    mutable_state().suppress_wifi_events = true;
}

void leave_dhcp_not_started() noexcept
{
    mutable_state().leave_dhcp_not_started = true;
}

void clear_failures() noexcept
{
    State& state = mutable_state();
    state.init_fails = false;
    state.stop_fails = false;
    state.deinit_fails = false;
    state.disconnect_fails = false;
    state.set_config_fails = false;
    state.connect_fails = false;
    state.create_ap_netif_fails = false;
    state.create_station_netif_fails = false;
    state.get_ap_ip_info_fails = false;
    state.suppress_ap_start_event = false;
    state.suppress_wifi_events = false;
    state.leave_dhcp_not_started = false;
}

}  // namespace thermo::wifi_stub

extern "C" esp_err_t esp_wifi_init(const wifi_init_config_t* config)
{
    (void)config;
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.init_calls;
    state.init_order = ++state.order;
    if (state.init_fails) {
        return ESP_FAIL;
    }
    state.initialized = true;
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_set_storage(wifi_storage_t storage)
{
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.set_storage_calls;
    state.set_storage_order = ++state.order;
    state.storage = storage;
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_deinit(void)
{
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.deinit_calls;
    if (!state.initialized) {
        return ESP_ERR_WIFI_NOT_INIT;
    }
    if (state.driver_state == thermo::wifi_stub::DriverState::started) {
        return ESP_ERR_WIFI_NOT_STOPPED;
    }
    if (state.deinit_fails) {
        return ESP_FAIL;
    }
    state.initialized = false;
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_stop(void)
{
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.stop_calls;
    if (state.stop_fails) {
        return ESP_FAIL;
    }
    if (state.driver_state == thermo::wifi_stub::DriverState::stopped) {
        return ESP_ERR_WIFI_NOT_STARTED;
    }
    state.stop_order = ++state.order;
    bool const ap_was_running =
        state.mode == WIFI_MODE_AP || state.mode == WIFI_MODE_APSTA;
    state.driver_state = thermo::wifi_stub::DriverState::stopped;
    if (ap_was_running) {
        thermo::wifi_stub::post_wifi_event(WIFI_EVENT_AP_STOP);
    }
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_set_mode(wifi_mode_t mode)
{
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.set_mode_calls;
    state.set_mode_order = ++state.order;
    state.mode = mode;
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_start(void)
{
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.start_calls;
    state.start_order = ++state.order;
    state.driver_state = thermo::wifi_stub::DriverState::started;
    bool const ap_runs =
        state.mode == WIFI_MODE_AP || state.mode == WIFI_MODE_APSTA;
    if (ap_runs && !state.suppress_ap_start_event) {
        thermo::wifi_stub::post_wifi_event(WIFI_EVENT_AP_START);
    }
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_set_config(wifi_interface_t interface,
                                         wifi_config_t* conf)
{
    auto& state = thermo::wifi_stub::mutable_state();
    if (interface == WIFI_IF_AP) {
        ++state.set_ap_config_calls;
        state.set_ap_config_order = ++state.order;
        if (state.set_config_fails) {
            return ESP_FAIL;
        }
        state.ap_config = conf->ap;
    } else if (interface == WIFI_IF_STA) {
        ++state.set_station_config_calls;
        state.set_station_config_order = ++state.order;
        if (state.set_config_fails) {
            return ESP_FAIL;
        }
        state.station_config = conf->sta;
    } else {
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_disconnect(void)
{
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.disconnect_calls;
    return state.disconnect_fails ? ESP_FAIL : ESP_OK;
}

extern "C" esp_err_t esp_wifi_connect(void)
{
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.connect_calls;
    state.connect_order = ++state.order;
    return state.connect_fails ? ESP_FAIL : ESP_OK;
}

extern "C" esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t* ap_info)
{
    if (ap_info == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.get_sta_ap_info_calls;
    if (!state.station_netif_up) {
        return ESP_ERR_WIFI_NOT_CONNECT;
    }
    ap_info->rssi = state.station_rssi;
    std::memcpy(ap_info->bssid, state.station_bssid.data(),
                state.station_bssid.size());
    ap_info->primary = state.station_channel;
    return ESP_OK;
}

extern "C" esp_netif_t* esp_netif_create_default_wifi_ap(void)
{
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.create_ap_netif_calls;
    if (state.create_ap_netif_fails) {
        return nullptr;
    }
    // The real default AP netif installs this handler once. The stub keeps it
    // for the process lifetime; reset() clears the state it reads, not the
    // handler.
    static bool handler_registered = false;
    if (!handler_registered) {
        esp_err_t const err = esp_event_handler_register(
            WIFI_EVENT, ESP_EVENT_ANY_ID,
            &thermo::wifi_stub::stub_wifi_event_handler, nullptr);
        if (err != ESP_OK) {
            ESP_LOGW(thermo::wifi_stub::kTag,
                     "could not register the AP event handler: %s",
                     esp_err_to_name(err));
        } else {
            handler_registered = true;
        }
    }
    return reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::ap_netif);
}

extern "C" esp_netif_t* esp_netif_create_default_wifi_sta(void)
{
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.create_station_netif_calls;
    if (state.create_station_netif_fails) {
        return nullptr;
    }
    return reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::station_netif);
}

// The stub netifs never reach lwIP, so the network stack itself is inert. The
// stub supplies this symbol as well as the netif calls: leaving it to the
// linux esp_netif loopback would pull that object into the link and duplicate
// `esp_netif_get_ip_info`.
extern "C" esp_err_t esp_netif_init(void)
{
    return ESP_OK;
}

extern "C" esp_err_t esp_netif_dhcps_stop(esp_netif_t* esp_netif)
{
    if (esp_netif !=
        reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::ap_netif)) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.dhcps_stop_calls;
    state.dhcps_status = ESP_NETIF_DHCP_STOPPED;
    return ESP_OK;
}

extern "C" esp_err_t esp_netif_dhcpc_stop(esp_netif_t* esp_netif)
{
    if (esp_netif !=
        reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::station_netif)) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.dhcpc_stop_calls;
    state.dhcpc_stop_order = ++state.order;
    if (state.station_dhcpc_status == ESP_NETIF_DHCP_STOPPED) {
        return ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED;
    }
    state.station_dhcpc_status = ESP_NETIF_DHCP_STOPPED;
    return ESP_OK;
}

extern "C" esp_err_t esp_netif_dhcpc_start(esp_netif_t* esp_netif)
{
    if (esp_netif !=
        reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::station_netif)) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.dhcpc_start_calls;
    state.dhcpc_start_order = ++state.order;
    if (state.station_dhcpc_status == ESP_NETIF_DHCP_STARTED) {
        return ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED;
    }
    state.station_dhcpc_status = ESP_NETIF_DHCP_STARTED;
    return ESP_OK;
}

extern "C" esp_err_t esp_netif_set_ip_info(esp_netif_t* esp_netif,
                                           const esp_netif_ip_info_t* ip_info)
{
    if (ip_info == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = thermo::wifi_stub::mutable_state();
    if (esp_netif ==
        reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::ap_netif)) {
        ++state.set_ap_ip_info_calls;
        state.ap_ip_info = *ip_info;
        return ESP_OK;
    }
    if (esp_netif ==
        reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::station_netif)) {
        ++state.set_station_ip_info_calls;
        state.set_station_ip_info_order = ++state.order;
        state.station_ip_info = *ip_info;
        return ESP_OK;
    }
    return ESP_ERR_INVALID_ARG;
}

extern "C" esp_err_t esp_netif_set_dns_info(esp_netif_t* esp_netif,
                                            esp_netif_dns_type_t type,
                                            esp_netif_dns_info_t* dns)
{
    if (dns == nullptr || type != ESP_NETIF_DNS_MAIN ||
        esp_netif !=
            reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::station_netif)) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.set_station_dns_info_calls;
    state.set_station_dns_info_order = ++state.order;
    state.station_dns_info = *dns;
    return ESP_OK;
}

extern "C" esp_err_t esp_netif_dhcps_start(esp_netif_t* esp_netif)
{
    if (esp_netif !=
        reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::ap_netif)) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.dhcps_start_calls;
    // ESP-IDF accepts the call on a down netif but leaves the server in INIT;
    // the AP_START handler is what actually starts it.
    state.dhcps_status =
        state.ap_netif_up ? ESP_NETIF_DHCP_STARTED : ESP_NETIF_DHCP_INIT;
    return ESP_OK;
}

extern "C" bool esp_netif_is_netif_up(esp_netif_t* esp_netif)
{
    auto const& state = thermo::wifi_stub::mutable_state();
    if (esp_netif ==
        reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::ap_netif)) {
        return state.ap_netif_up;
    }
    if (esp_netif ==
        reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::station_netif)) {
        return state.station_netif_up;
    }
    return false;
}

extern "C" esp_err_t esp_netif_dhcps_get_status(esp_netif_t* esp_netif,
                                                esp_netif_dhcp_status_t* status)
{
    if (status == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    if (esp_netif !=
        reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::ap_netif)) {
        return ESP_ERR_INVALID_ARG;
    }
    *status = thermo::wifi_stub::mutable_state().dhcps_status;
    return ESP_OK;
}

// The stub's netifs are placeholders, so the address is the one the wrapper
// configured rather than one read from lwIP.
extern "C" esp_err_t esp_netif_get_ip_info(esp_netif_t* esp_netif,
                                           esp_netif_ip_info_t* ip_info)
{
    if (ip_info == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    *ip_info = {};
    if (esp_netif ==
        reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::ap_netif)) {
        auto& state = thermo::wifi_stub::mutable_state();
        ++state.get_ap_ip_info_calls;
        if (state.get_ap_ip_info_fails) {
            return ESP_FAIL;
        }
        *ip_info = state.ap_ip_info;
        return ESP_OK;
    }
    if (esp_netif ==
        reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::station_netif)) {
        *ip_info = thermo::wifi_stub::mutable_state().station_ip_info;
        return ESP_OK;
    }
    return ESP_ERR_INVALID_ARG;
}

// The stub's netifs are placeholders, not real `esp_netif` objects, so this
// records the request instead of calling the linux `esp_netif_destroy`, which
// would dereference them. A foreign pointer is a caller bug: report it rather
// than dropping it, but keep the mock non-fatal.
extern "C" void esp_netif_destroy_default_wifi(void* esp_netif)
{
    auto& state = thermo::wifi_stub::mutable_state();
    if (esp_netif ==
        reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::ap_netif)) {
        ++state.destroy_ap_netif_calls;
        return;
    }
    if (esp_netif ==
        reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::station_netif)) {
        ++state.destroy_station_netif_calls;
        return;
    }
    ESP_LOGE(thermo::wifi_stub::kTag,
             "esp_netif_destroy_default_wifi: unknown netif %p", esp_netif);
}
