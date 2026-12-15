// ESP-IDF WiFi C API implementation for the opt-in Linux `mac80211_hwsim`
// backend. `espidfcpp::WifiRadio` keeps its normal driver call sequence; this
// file maps it onto two virtual interfaces, `hostapd` for the SoftAP and
// `wpa_supplicant` for the station.
#include "hal_hwsim/esp_wifi_hwsim.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_ip_addr.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

namespace thermo::hwsim {
namespace detail {

enum class Result : std::uint8_t { failure = 0, success };

constexpr char kTag[] = "wifi_hwsim";
constexpr char kAccessPointInterface[] = "wlan0";
constexpr char kStationInterface[] = "wlan1";
constexpr char kScratchDir[] = "/tmp/thermo-hwsim";
constexpr char kHostapdConfig[] = "/tmp/thermo-hwsim/hostapd.conf";
constexpr char kHostapdControl[] = "/tmp/thermo-hwsim/hostapd";
constexpr char kSupplicantConfig[] = "/tmp/thermo-hwsim/supplicant.conf";
constexpr char kSupplicantControl[] = "/tmp/thermo-hwsim/supplicant";
constexpr int kAssociationAttempts = 100;
constexpr int kAssociationDelayMs = 200;
constexpr int kInterfacePollAttempts = 50;
constexpr int kInterfacePollDelayMs = 100;
// No DHCP runs on the virtual radios, so the station address is fixed: the
// second address on the firmware AP subnet (172.168.99.1/24, set by
// `WifiRadio`). The wrapper ignores a zero address, so never post 0.0.0.0.
constexpr std::uint8_t kStationAddressLastOctet = 2;
// Reported when `wpa_cli signal_poll` has no usable RSSI for this station.
constexpr std::int8_t kSyntheticStationRssi = -50;
// The connected pair is delivered this long after `esp_wifi_connect()`
// returns; see `deliver_station_connected`.
constexpr int kStationEventDelayMs = 100;
// The integration AP is fixed on channel 1. Without this the station scans
// every band, which takes over ten seconds on mac80211_hwsim.
constexpr char kScanFrequency[] = "2412";

State g_state{};
char ap_netif{};
char station_netif{};
esp_netif_ip_info_t g_ap_ip_info{};

State& mutable_state() noexcept
{
    return g_state;
}

[[nodiscard]] Result run(std::string const& command) noexcept
{
    int const status = std::system(command.c_str());
    if (status != 0) {
        ESP_LOGE(kTag, "command failed (%d): %s", status, command.c_str());
        return Result::failure;
    }
    return Result::success;
}

[[nodiscard]] Result quiet_run(std::string const& command) noexcept
{
    std::string const redirected = command + " >/dev/null 2>&1";
    return std::system(redirected.c_str()) == 0 ? Result::success
                                                : Result::failure;
}

[[nodiscard]] Result write_config(std::string const& path,
                                  std::string const& body) noexcept
{
    std::ofstream output{path, std::ios::out | std::ios::trunc};
    if (!output) {
        ESP_LOGE(kTag, "cannot write %s", path.c_str());
        return Result::failure;
    }
    output << body;
    output.close();
    if (!output) {
        ESP_LOGE(kTag, "cannot finish writing %s", path.c_str());
        return Result::failure;
    }
    return Result::success;
}

[[nodiscard]] std::string to_string_truncated(std::uint8_t const* data,
                                              std::size_t maximum) noexcept
{
    if (data == nullptr || maximum == 0) {
        return {};
    }

    auto const* begin = reinterpret_cast<char const*>(data);
    auto const* end = std::find(begin, begin + maximum, '\0');
    return std::string(begin, end);
}

[[nodiscard]] constexpr bool has_line_break(std::string const& value) noexcept
{
    return value.find('\n') != std::string::npos ||
           value.find('\r') != std::string::npos;
}

[[nodiscard]] constexpr std::string quoted(std::string const& value) noexcept
{
    std::string result;
    result.reserve(value.size() + 2);
    for (char const character : value) {
        if (character == '\\' || character == '"') {
            result.push_back('\\');
        }
        result.push_back(character);
    }
    return result;
}

void post_wifi_event(std::int32_t event_id) noexcept
{
    esp_err_t const err = esp_event_post(WIFI_EVENT, event_id, nullptr, 0, 0);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "could not post WiFi event %d: %s",
                 static_cast<int>(event_id), esp_err_to_name(err));
    }
}

// The station link comes up in the same order the chip driver delivers it:
// association first, then the address. The wrapper clears any stale address
// on `STA_CONNECTED` and only reports `connected` after `GOT_IP`.
void post_station_connected() noexcept
{
    post_wifi_event(WIFI_EVENT_STA_CONNECTED);
    ip_event_got_ip_t got_ip{};
    got_ip.ip_info.ip.addr =
        ESP_IP4TOADDR(172, 168, 99, kStationAddressLastOctet);
    esp_err_t const err = esp_event_post(IP_EVENT, IP_EVENT_STA_GOT_IP, &got_ip,
                                         sizeof(got_ip), 0);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "could not post IP event %d: %s", IP_EVENT_STA_GOT_IP,
                 esp_err_to_name(err));
    }
}

// A deliberate leave, never a dropout: with `WIFI_REASON_ASSOC_LEAVE` the
// wrapper keeps its `connecting` state while the caller reconfigures or
// restarts the station, instead of scheduling a retry.
void post_station_disconnected() noexcept
{
    wifi_event_sta_disconnected_t disconnected{};
    disconnected.reason = WIFI_REASON_ASSOC_LEAVE;
    esp_err_t const err =
        esp_event_post(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &disconnected,
                       sizeof(disconnected), 0);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "could not post WiFi event %d: %s",
                 WIFI_EVENT_STA_DISCONNECTED, esp_err_to_name(err));
    }
}

[[nodiscard]] Result wpa_state_completed() noexcept
{
    std::string const command =
        std::string{"wpa_cli -p "} + kSupplicantControl + " -i " +
        kStationInterface + " status | grep -q 'wpa_state=COMPLETED'";
    return quiet_run(command);
}

void deliver_station_connected(void* argument) noexcept
{
    (void)argument;
    // `esp_wifi_connect()` blocks until association completes, unlike the
    // chip driver, which returns at once and delivers these events later.
    // Posting inline would race `WifiRadio::start_station()`, which stores
    // `connecting` after `esp_wifi_connect()` returns and would overwrite
    // the `connected` state `GOT_IP` just set. Deliver after a short delay,
    // as the chip driver effectively does, and re-check the link so a
    // disconnect that landed in between drops the stale pair.
    vTaskDelay(pdMS_TO_TICKS(kStationEventDelayMs));
    State& state = mutable_state();
    if (state.station_running == Active::active &&
        wpa_state_completed() == Result::success) {
        post_station_connected();
    }
    vTaskDelete(nullptr);
}

void post_station_connected_deferred() noexcept
{
    BaseType_t const created =
        xTaskCreate(&deliver_station_connected, "hwsim_sta_evt", 3072, nullptr,
                    tskIDLE_PRIORITY + 4, nullptr);
    if (created != pdPASS) {
        ESP_LOGW(kTag, "station event task creation failed; posting now");
        post_station_connected();
    }
}

[[nodiscard]] std::int8_t station_rssi() noexcept
{
    std::string const command = std::string{"wpa_cli -p "} +
                                kSupplicantControl + " -i " +
                                kStationInterface + " signal_poll 2>/dev/null";
    FILE* const pipe = popen(command.c_str(), "r");
    if (pipe == nullptr) {
        return kSyntheticStationRssi;
    }
    char output[512]{};
    std::size_t used = 0;
    char buffer[128]{};
    while (fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        for (char const* cursor = buffer;
             *cursor != '\0' && used < sizeof(output) - 1; ++cursor) {
            output[used] = *cursor;
            ++used;
        }
    }
    pclose(pipe);
    char const* const rssi = std::strstr(output, "RSSI=");
    if (rssi == nullptr) {
        return kSyntheticStationRssi;
    }
    char const* cursor = rssi + 5;
    bool const negative = *cursor == '-';
    if (negative) {
        ++cursor;
    }
    int magnitude = 0;
    bool any_digit = false;
    while (*cursor >= '0' && *cursor <= '9') {
        any_digit = true;
        magnitude = magnitude * 10 + (*cursor - '0');
        ++cursor;
        if (magnitude > 127) {
            return kSyntheticStationRssi;
        }
    }
    int const value = negative ? -magnitude : magnitude;
    if (!any_digit || value >= 0) {
        return kSyntheticStationRssi;
    }
    return static_cast<std::int8_t>(value);
}

[[nodiscard]] Result stop_access_point() noexcept
{
    State& state = mutable_state();
    if (state.access_point_running == Active::inactive) {
        return Result::success;
    }
    std::string const command = std::string{"hostapd_cli -p "} +
                                kHostapdControl + " -i " +
                                kAccessPointInterface + " terminate";
    if (quiet_run(command) != Result::success) {
        ESP_LOGW(kTag, "hostapd did not stop cleanly");
    }
    state.access_point_running = Active::inactive;
    post_wifi_event(WIFI_EVENT_AP_STOP);
    return Result::success;
}

[[nodiscard]] Result stop_station() noexcept
{
    State& state = mutable_state();
    if (state.station_running == Active::inactive) {
        return Result::success;
    }
    std::string const command = std::string{"wpa_cli -p "} +
                                kSupplicantControl + " -i " +
                                kStationInterface + " terminate";
    if (quiet_run(command) != Result::success) {
        ESP_LOGW(kTag, "wpa_supplicant did not stop cleanly");
    }
    state.station_running = Active::inactive;
    post_station_disconnected();
    return Result::success;
}

[[nodiscard]] Result start_access_point(wifi_ap_config_t const& config) noexcept
{
    State& state = mutable_state();
    if (stop_access_point() != Result::success) {
        return Result::failure;
    }

    std::string const ssid =
        to_string_truncated(config.ssid, sizeof(config.ssid));
    if (has_line_break(ssid)) {
        ESP_LOGE(kTag, "AP SSID contains a line break");
        return Result::failure;
    }

    std::string body =
        std::string{"interface="} + kAccessPointInterface +
        "\ndriver=nl80211\nctrl_interface=" + kHostapdControl +
        "\nssid=" + ssid +
        "\nhw_mode=g\nchannel=" + std::to_string(config.channel) +
        "\nmax_num_sta=" + std::to_string(config.max_connection) +
        "\nignore_broadcast_ssid=" +
        std::to_string(config.ssid_hidden == 0 ? 0 : 1) + "\n";

    if (config.password[0] != '\0') {
        std::string const password =
            to_string_truncated(config.password, sizeof(config.password));
        if (has_line_break(password)) {
            ESP_LOGE(kTag, "AP password contains a line break");
            return Result::failure;
        }
        body += "wpa=2\nwpa_passphrase=" + password +
                "\nwpa_key_mgmt=WPA-PSK\nrsn_pairwise=CCMP\n";
    }

    if (write_config(kHostapdConfig, body) != Result::success) {
        return Result::failure;
    }
    if (run(std::string{"hostapd -B -t "} + kHostapdConfig) !=
        Result::success) {
        return Result::failure;
    }
    // Wait a bit to give the kernel a chance to perform the updates.
    vTaskDelay(pdMS_TO_TICKS(300));
    state.access_point_running = Active::active;
    ++state.access_point_starts;
    post_wifi_event(WIFI_EVENT_AP_START);
    return Result::success;
}

[[nodiscard]] Result start_station(wifi_sta_config_t const& config) noexcept
{
    State& state = mutable_state();
    if (stop_station() != Result::success) {
        return Result::failure;
    }

    std::string const ssid =
        to_string_truncated(config.ssid, sizeof(config.ssid));
    std::string const password =
        to_string_truncated(config.password, sizeof(config.password));
    if (has_line_break(ssid) || has_line_break(password)) {
        ESP_LOGE(kTag, "station credentials contain a line break");
        return Result::failure;
    }

    // No `ctrl_interface_group`: the hwsim flow runs as the work tree's owner,
    // so wpa_supplicant cannot chown the control socket to group 0. Left
    // unset, it keeps the caller's group, which wpa_cli shares.
    std::string body = std::string{"ctrl_interface="} + kSupplicantControl +
                       "\nupdate_config=1\nnetwork={\n    ssid=\"" +
                       quoted(ssid) + "\"\n";
    if (password.empty()) {
        body += "    key_mgmt=NONE\n";
    } else {
        body += "    psk=\"" + quoted(password) + "\"\n    key_mgmt=WPA-PSK\n";
    }
    body += "    scan_freq=" + std::string{kScanFrequency} + "\n}\n";

    if (write_config(kSupplicantConfig, body) != Result::success) {
        return Result::failure;
    }
    if (run(std::string{"wpa_supplicant -B -i "} + kStationInterface +
            " -D nl80211 -c " + kSupplicantConfig) != Result::success) {
        return Result::failure;
    }
    // wpa_supplicant needs a moment to open its control socket before the
    // wrapper's disconnect/connect calls arrive.
    vTaskDelay(pdMS_TO_TICKS(1000));
    state.station_running = Active::active;
    ++state.station_starts;
    return Result::success;
}

[[nodiscard]] constexpr Active wants_access_point(wifi_mode_t mode) noexcept
{
    return mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA ? Active::active
                                                           : Active::inactive;
}

[[nodiscard]] constexpr Active wants_station(wifi_mode_t mode) noexcept
{
    return mode == WIFI_MODE_STA || mode == WIFI_MODE_APSTA ? Active::active
                                                            : Active::inactive;
}

[[nodiscard]] Result sync_interfaces() noexcept
{
    State& state = mutable_state();
    if (wants_access_point(state.mode) == Active::inactive &&
        stop_access_point() != Result::success) {
        return Result::failure;
    }
    if (wants_access_point(state.mode) == Active::inactive) {
        state.access_point_configured = Active::inactive;
    }
    if (wants_station(state.mode) == Active::inactive &&
        stop_station() != Result::success) {
        return Result::failure;
    }
    if (wants_station(state.mode) == Active::inactive) {
        state.station_configured = Active::inactive;
    }
    if (wants_access_point(state.mode) == Active::active &&
        state.access_point_configured == Active::active &&
        state.access_point_running == Active::inactive &&
        start_access_point(state.ap_config) != Result::success) {
        return Result::failure;
    }
    if (wants_station(state.mode) == Active::active &&
        state.station_configured == Active::active &&
        state.station_running == Active::inactive &&
        start_station(state.station_config) != Result::success) {
        return Result::failure;
    }
    return Result::success;
}

}  // namespace detail

State const& state() noexcept
{
    return detail::g_state;
}

void simulate_access_point_death() noexcept
{
    std::string const command = std::string{"hostapd_cli -p "} +
                                detail::kHostapdControl + " -i " +
                                detail::kAccessPointInterface + " terminate";
    if (detail::quiet_run(command) != detail::Result::success) {
        ESP_LOGW(detail::kTag, "hostapd did not stop for the death test");
    }
    // Deliberately leave `access_point_running` active: only the event is
    // simulated, exactly as an external hostapd death would appear.
    detail::post_wifi_event(WIFI_EVENT_AP_STOP);
}

}  // namespace thermo::hwsim

extern "C" esp_err_t esp_wifi_init(const wifi_init_config_t* config)
{
    (void)config;
    auto& state = thermo::hwsim::detail::mutable_state();
    if (state.initialized == thermo::hwsim::Active::active) {
        return ESP_OK;
    }
    if (thermo::hwsim::detail::run("modprobe mac80211_hwsim radios=2") !=
        thermo::hwsim::detail::Result::success) {
        return ESP_FAIL;
    }
    // cfg80211/nl80211 are registered asynchronously with the module:
    // hostapd can see a radio through `ip` before netlink serves it, and
    // the first load on the WSL spike took longer than a fixed 500 ms
    // sleep for the radios to appear at all. Poll for both interfaces
    // instead of sleeping once.
    bool radios_ready = false;
    for (int attempt = 0;
         attempt < thermo::hwsim::detail::kInterfacePollAttempts; ++attempt) {
        if (thermo::hwsim::detail::quiet_run(
                std::string{"ip link show "} +
                thermo::hwsim::detail::kAccessPointInterface) ==
                thermo::hwsim::detail::Result::success &&
            thermo::hwsim::detail::quiet_run(
                std::string{"ip link show "} +
                thermo::hwsim::detail::kStationInterface) ==
                thermo::hwsim::detail::Result::success) {
            radios_ready = true;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(thermo::hwsim::detail::kInterfacePollDelayMs));
    }
    if (!radios_ready) {
        ESP_LOGE(thermo::hwsim::detail::kTag, "hwsim radios did not appear");
        return ESP_FAIL;
    }
    if (thermo::hwsim::detail::run("ip link set wlan0 up") !=
            thermo::hwsim::detail::Result::success ||
        thermo::hwsim::detail::run("ip link set wlan1 up") !=
            thermo::hwsim::detail::Result::success) {
        return ESP_FAIL;
    }
    if (thermo::hwsim::detail::quiet_run(
            std::string{"mkdir -p "} + thermo::hwsim::detail::kScratchDir +
            "/hostapd " + thermo::hwsim::detail::kScratchDir + "/supplicant") !=
        thermo::hwsim::detail::Result::success) {
        return ESP_FAIL;
    }
    state.initialized = thermo::hwsim::Active::active;
    return ESP_OK;
}

// The backend keeps its interface configuration in ephemeral scratch files
// rather than NVS, so the requested storage type is accepted but has no
// effect. The wrapper still requires a successful call before it starts the
// driver, and the real driver rejects it before `esp_wifi_init()`.
extern "C" esp_err_t esp_wifi_set_storage(wifi_storage_t storage)
{
    (void)storage;
    auto& state = thermo::hwsim::detail::mutable_state();
    if (state.initialized == thermo::hwsim::Active::inactive) {
        return ESP_ERR_WIFI_NOT_INIT;
    }
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_deinit(void)
{
    auto& state = thermo::hwsim::detail::mutable_state();
    if (state.initialized == thermo::hwsim::Active::inactive) {
        return ESP_ERR_WIFI_NOT_INIT;
    }
    state.driver_started = thermo::hwsim::Active::inactive;
    state.mode = WIFI_MODE_NULL;
    if (thermo::hwsim::detail::sync_interfaces() !=
        thermo::hwsim::detail::Result::success) {
        ESP_LOGE(thermo::hwsim::detail::kTag,
                 "deinit could not stop the WiFi daemons");
        return ESP_FAIL;
    }
    // Leave `mac80211_hwsim` loaded: it is host-wide state, and unloading it
    // would disturb any other user of the virtual radios.
    state = thermo::hwsim::State{};
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_stop(void)
{
    auto& state = thermo::hwsim::detail::mutable_state();
    if (state.initialized == thermo::hwsim::Active::inactive) {
        return ESP_ERR_WIFI_NOT_INIT;
    }
    // The daemons stay up: the wrapper follows every stop with a `set_mode`
    // and a start, and tearing hostapd down here would turn each interface
    // change into a full AP restart.
    state.driver_started = thermo::hwsim::Active::inactive;
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_set_mode(wifi_mode_t mode)
{
    auto& state = thermo::hwsim::detail::mutable_state();
    if (state.initialized == thermo::hwsim::Active::inactive) {
        return ESP_ERR_WIFI_NOT_INIT;
    }
    state.mode = mode;
    if (state.driver_started == thermo::hwsim::Active::inactive) {
        return ESP_OK;
    }
    return thermo::hwsim::detail::sync_interfaces() ==
                   thermo::hwsim::detail::Result::success
               ? ESP_OK
               : ESP_FAIL;
}

extern "C" esp_err_t esp_wifi_start(void)
{
    auto& state = thermo::hwsim::detail::mutable_state();
    if (state.initialized == thermo::hwsim::Active::inactive) {
        return ESP_ERR_WIFI_NOT_INIT;
    }
    state.driver_started = thermo::hwsim::Active::active;
    if (thermo::hwsim::detail::sync_interfaces() !=
        thermo::hwsim::detail::Result::success) {
        state.driver_started = thermo::hwsim::Active::inactive;
        return ESP_FAIL;
    }
    // The AP may have been running throughout the stop/set_mode sequence, so
    // report its start for this driver start.
    if (state.access_point_running == thermo::hwsim::Active::active) {
        thermo::hwsim::detail::post_wifi_event(WIFI_EVENT_AP_START);
    }
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_set_config(wifi_interface_t interface,
                                         wifi_config_t* conf)
{
    auto& state = thermo::hwsim::detail::mutable_state();
    if (state.initialized == thermo::hwsim::Active::inactive ||
        conf == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    bool const driver_running =
        state.driver_started == thermo::hwsim::Active::active;
    if (interface == WIFI_IF_AP) {
        state.ap_config = conf->ap;
        state.access_point_configured = thermo::hwsim::Active::active;
        if (driver_running && thermo::hwsim::detail::stop_access_point() !=
                                  thermo::hwsim::detail::Result::success) {
            return ESP_FAIL;
        }
    } else if (interface == WIFI_IF_STA) {
        state.station_config = conf->sta;
        state.station_configured = thermo::hwsim::Active::active;
        if (driver_running && thermo::hwsim::detail::stop_station() !=
                                  thermo::hwsim::detail::Result::success) {
            return ESP_FAIL;
        }
    } else {
        return ESP_ERR_INVALID_ARG;
    }
    if (!driver_running) {
        return ESP_OK;
    }
    return thermo::hwsim::detail::sync_interfaces() ==
                   thermo::hwsim::detail::Result::success
               ? ESP_OK
               : ESP_FAIL;
}

extern "C" esp_err_t esp_wifi_disconnect(void)
{
    auto& state = thermo::hwsim::detail::mutable_state();
    if (state.initialized == thermo::hwsim::Active::inactive) {
        return ESP_ERR_WIFI_NOT_INIT;
    }
    if (state.station_running == thermo::hwsim::Active::inactive) {
        return ESP_OK;
    }
    std::string const command =
        std::string{"wpa_cli -p "} + thermo::hwsim::detail::kSupplicantControl +
        " -i " + thermo::hwsim::detail::kStationInterface + " disconnect";
    if (thermo::hwsim::detail::quiet_run(command) !=
        thermo::hwsim::detail::Result::success) {
        return ESP_FAIL;
    }
    thermo::hwsim::detail::post_station_disconnected();
    return ESP_OK;
}

extern "C" esp_err_t esp_wifi_connect(void)
{
    auto& state = thermo::hwsim::detail::mutable_state();
    if (state.initialized == thermo::hwsim::Active::inactive) {
        return ESP_ERR_WIFI_NOT_INIT;
    }
    if (state.station_running == thermo::hwsim::Active::inactive) {
        return ESP_ERR_INVALID_STATE;
    }
    // The wrapper disconnects immediately before connecting. wpa_supplicant
    // ignores a reconnect sent in the same instant as the disconnect, so let
    // it settle into the DISCONNECTED state first.
    vTaskDelay(pdMS_TO_TICKS(1000));
    std::string const command =
        std::string{"wpa_cli -p "} + thermo::hwsim::detail::kSupplicantControl +
        " -i " + thermo::hwsim::detail::kStationInterface + " reconnect";
    if (thermo::hwsim::detail::quiet_run(command) !=
        thermo::hwsim::detail::Result::success) {
        return ESP_FAIL;
    }
    // A fresh wpa_supplicant can still be scanning when reconnect arrives.
    // Wait for the association so callers see a connected station, as they do
    // on the chip driver.
    for (int attempt = 0; attempt < thermo::hwsim::detail::kAssociationAttempts;
         ++attempt) {
        if (thermo::hwsim::detail::wpa_state_completed() ==
            thermo::hwsim::detail::Result::success) {
            thermo::hwsim::detail::post_station_connected_deferred();
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(thermo::hwsim::detail::kAssociationDelayMs));
    }
    ESP_LOGW(thermo::hwsim::detail::kTag, "station did not associate");
    return ESP_FAIL;
}

extern "C" esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t* ap_info)
{
    if (ap_info == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = thermo::hwsim::detail::mutable_state();
    if (state.station_running == thermo::hwsim::Active::inactive ||
        thermo::hwsim::detail::wpa_state_completed() !=
            thermo::hwsim::detail::Result::success) {
        return ESP_ERR_WIFI_NOT_CONNECT;
    }
    *ap_info = {};
    ap_info->rssi = thermo::hwsim::detail::station_rssi();
    return ESP_OK;
}

extern "C" esp_netif_t* esp_netif_create_default_wifi_ap(void)
{
    return reinterpret_cast<esp_netif_t*>(&thermo::hwsim::detail::ap_netif);
}

extern "C" esp_netif_t* esp_netif_create_default_wifi_sta(void)
{
    return reinterpret_cast<esp_netif_t*>(
        &thermo::hwsim::detail::station_netif);
}

// The backend's netifs are placeholders, so the network stack and the address
// the wrapper sets through them stay inert; hostapd owns the integration's
// addressing. Supplying these symbols keeps the linux esp_netif loopback out
// of the link, which would otherwise duplicate them.
extern "C" esp_err_t esp_netif_init(void)
{
    return ESP_OK;
}

extern "C" esp_err_t esp_netif_dhcps_stop(esp_netif_t* esp_netif)
{
    (void)esp_netif;
    return ESP_OK;
}

extern "C" esp_err_t esp_netif_set_ip_info(esp_netif_t* esp_netif,
                                           const esp_netif_ip_info_t* ip_info)
{
    if (ip_info == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    if (esp_netif ==
        reinterpret_cast<esp_netif_t*>(&thermo::hwsim::detail::ap_netif)) {
        thermo::hwsim::detail::g_ap_ip_info = *ip_info;
    }
    return ESP_OK;
}

extern "C" esp_err_t esp_netif_get_ip_info(esp_netif_t* esp_netif,
                                           esp_netif_ip_info_t* ip_info)
{
    if (ip_info == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    *ip_info = {};
    if (esp_netif ==
        reinterpret_cast<esp_netif_t*>(&thermo::hwsim::detail::ap_netif)) {
        *ip_info = thermo::hwsim::detail::g_ap_ip_info;
        return ESP_OK;
    }
    if (esp_netif ==
        reinterpret_cast<esp_netif_t*>(&thermo::hwsim::detail::station_netif)) {
        return ESP_OK;
    }
    return ESP_ERR_INVALID_ARG;
}

extern "C" esp_err_t esp_netif_dhcps_start(esp_netif_t* esp_netif)
{
    (void)esp_netif;
    return ESP_OK;
}

extern "C" bool esp_netif_is_netif_up(esp_netif_t* esp_netif)
{
    if (esp_netif ==
        reinterpret_cast<esp_netif_t*>(&thermo::hwsim::detail::ap_netif)) {
        return thermo::hwsim::state().access_point_running ==
               thermo::hwsim::Active::active;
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
        reinterpret_cast<esp_netif_t*>(&thermo::hwsim::detail::ap_netif)) {
        return ESP_ERR_INVALID_ARG;
    }
    *status = thermo::hwsim::state().access_point_running ==
                      thermo::hwsim::Active::active
                  ? ESP_NETIF_DHCP_STARTED
                  : ESP_NETIF_DHCP_STOPPED;
    return ESP_OK;
}

// The backend's netifs are placeholders, so there is nothing to release; the
// daemons were already stopped by `esp_wifi_deinit`.
extern "C" void esp_netif_destroy_default_wifi(void* esp_netif)
{
    (void)esp_netif;
}
