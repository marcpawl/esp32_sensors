// Software implementation of the ESP-IDF WiFi driver calls used by
// `espidfcpp::WifiRadio` on the linux target.
#include "hal_stub/esp_wifi_stub.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi_default.h"
#pragma GCC diagnostic pop

// NOLINTEND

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

}  // namespace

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
}

}  // namespace thermo::wifi_stub

extern "C" esp_err_t esp_wifi_init(const wifi_init_config_t* config)
{
    (void)config;
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.init_calls;
    if (state.init_fails) {
        return ESP_FAIL;
    }
    state.initialized = true;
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
    state.driver_state = thermo::wifi_stub::DriverState::stopped;
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_set_mode(wifi_mode_t mode)
{
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.set_mode_calls;
    state.mode = mode;
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_start(void)
{
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.start_calls;
    state.driver_state = thermo::wifi_stub::DriverState::started;
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_set_config(wifi_interface_t interface,
                                         wifi_config_t* conf)
{
    auto& state = thermo::wifi_stub::mutable_state();
    if (interface == WIFI_IF_AP) {
        ++state.set_ap_config_calls;
        if (state.set_config_fails) {
            return ESP_FAIL;
        }
        state.ap_config = conf->ap;
    } else if (interface == WIFI_IF_STA) {
        ++state.set_station_config_calls;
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
    return state.connect_fails ? ESP_FAIL : ESP_OK;
}

extern "C" esp_netif_t* esp_netif_create_default_wifi_ap(void)
{
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.create_ap_netif_calls;
    if (state.create_ap_netif_fails) {
        return nullptr;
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
    ++thermo::wifi_stub::mutable_state().dhcps_stop_calls;
    return ESP_OK;
}

extern "C" esp_err_t esp_netif_set_ip_info(esp_netif_t* esp_netif,
                                           const esp_netif_ip_info_t* ip_info)
{
    if (ip_info == nullptr || esp_netif != reinterpret_cast<esp_netif_t*>(
                                               &thermo::wifi_stub::ap_netif)) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = thermo::wifi_stub::mutable_state();
    ++state.set_ap_ip_info_calls;
    state.ap_ip_info = *ip_info;
    return ESP_OK;
}

extern "C" esp_err_t esp_netif_dhcps_start(esp_netif_t* esp_netif)
{
    if (esp_netif !=
        reinterpret_cast<esp_netif_t*>(&thermo::wifi_stub::ap_netif)) {
        return ESP_ERR_INVALID_ARG;
    }
    ++thermo::wifi_stub::mutable_state().dhcps_start_calls;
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
