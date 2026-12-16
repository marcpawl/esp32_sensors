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

#include "utility/static_string.hpp"
#include "utility/to_string.hpp"

namespace thermo::hwsim {
namespace detail {

enum class Result : std::uint8_t { failure = 0, success };

// Longest generated command or config file (hostapd/supplicant) with room
// for escaped credentials; fixed capacity keeps the analyzer and the host
// build free of heap allocation.
constexpr std::size_t kTextCapacity = 512;
using Text = utility::static_string<kTextCapacity>;

constexpr char kTag[] = "wifi_hwsim";
constexpr char kAccessPointInterface[] = "wlan0";
constexpr char kStationInterface[] = "wlan1";
constexpr char kScratchDir[] = "/tmp/thermo-hwsim";
constexpr char kHostapdConfig[] = "/tmp/thermo-hwsim/hostapd.conf";
constexpr char kHostapdControl[] = "/tmp/thermo-hwsim/hostapd";
constexpr char kSupplicantConfig[] = "/tmp/thermo-hwsim/supplicant.conf";
constexpr char kSupplicantControl[] = "/tmp/thermo-hwsim/supplicant";
// 50 x 200 ms = 10 s of polling. Unrestricted scanning took 9.7 s from
// supplicant start to COMPLETED on channel 6 in the Linux Mint Bucket 1
// spike, and the supplicant has already been scanning while the config and
// disconnect settle when this poll starts. The cap keeps the whole connect
// inside the connectivity test's 15 s station deadline.
constexpr int kAssociationAttempts = 50;
constexpr int kAssociationDelayMs = 200;
constexpr int kInterfacePollAttempts = 50;
constexpr int kInterfacePollDelayMs = 100;
// No DHCP runs on the virtual radios, so the station address is fixed: the
// second address on the firmware AP subnet (172.168.99.1/24, set by
// `WifiRadio`). The wrapper ignores a zero address, so never post 0.0.0.0.
constexpr std::uint8_t kStationAddressLastOctet = 2;
// Reported when `wpa_cli signal_poll` has no usable RSSI for this station.
constexpr std::int8_t kSyntheticStationRssi = -50;
// Synthetic BSSID/channel reported for the simulator's fixed BSS so a learned
// AP cache has stable values across restarts. hwsim ignores the cached hint
// when associating, so it never changes connection timing.
constexpr std::uint8_t kSyntheticStationBssid[6]{0x02, 0x00, 0x00,
                                                 0x00, 0x00, 0x01};
constexpr std::uint8_t kDefaultStationChannel = 6;
// The connected pair is delivered this long after `esp_wifi_connect()`
// returns; see `deliver_station_connected`.
constexpr int kStationEventDelayMs = 100;

State g_state{};
char ap_netif{};
char station_netif{};
esp_netif_ip_info_t g_ap_ip_info{};

State& mutable_state() noexcept
{
    return g_state;
}

[[nodiscard]] Result run(Text const& command) noexcept
{
    int const status = std::system(command.c_str());
    if (status != 0) {
        ESP_LOGE(kTag, "command failed (%d): %s", status, command.c_str());
        return Result::failure;
    }
    return Result::success;
}

[[nodiscard]] Result quiet_run(Text const& command) noexcept
{
    Text redirected{command};
    redirected += " >/dev/null 2>&1";
    return std::system(redirected.c_str()) == 0 ? Result::success
                                                : Result::failure;
}

[[nodiscard]] Result write_config(char const* path, Text const& body) noexcept
{
    std::ofstream output{path, std::ios::out | std::ios::trunc};
    if (!output) {
        ESP_LOGE(kTag, "cannot write %s", path);
        return Result::failure;
    }
    output << body.c_str();
    output.close();
    if (!output) {
        ESP_LOGE(kTag, "cannot finish writing %s", path);
        return Result::failure;
    }
    return Result::success;
}

[[nodiscard]] Text to_string_truncated(std::uint8_t const* data,
                                       std::size_t maximum) noexcept
{
    Text result;
    if (data == nullptr || maximum == 0) {
        return result;
    }

    auto const* begin = reinterpret_cast<char const*>(data);
    auto const* end = std::find(begin, begin + maximum, '\0');
    result.append(begin, static_cast<std::size_t>(end - begin));
    return result;
}

[[nodiscard]] constexpr bool has_line_break(Text const& value) noexcept
{
    for (char const character : value) {
        if (character == '\n' || character == '\r') {
            return true;
        }
    }
    return false;
}

[[nodiscard]] constexpr Text quoted(Text const& value) noexcept
{
    Text result;
    for (char const character : value) {
        if (character == '\\' || character == '"') {
            result.push_back('\\');
        }
        result.push_back(character);
    }
    return result;
}

[[nodiscard]] Text wpa_cli_command(char const* suffix) noexcept
{
    Text command{"wpa_cli -p "};
    command += kSupplicantControl;
    command += " -i ";
    command += kStationInterface;
    command += ' ';
    command += suffix;
    return command;
}

[[nodiscard]] Text ip_link_command(char const* interface_name) noexcept
{
    Text command{"ip link show "};
    command += interface_name;
    return command;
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
    return quiet_run(wpa_cli_command("status | grep -q 'wpa_state=COMPLETED'"));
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
    Text const command = wpa_cli_command("signal_poll 2>/dev/null");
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

// Stop hostapd and wait for it to release the interface. `hostapd_cli` has
// no `terminate` command in this image's hostapd 2.10 (it replies
// `Unknown command 'terminate'` and the daemon keeps running, holding
// wlan0 against any relaunch), so ask with SIGTERM, which hostapd handles
// cleanly.
[[nodiscard]] Result terminate_hostapd() noexcept
{
    if (quiet_run("pkill -x hostapd") != Result::success) {
        ESP_LOGW(kTag, "hostapd did not stop cleanly");
    }
    for (int attempt = 0; attempt < kInterfacePollAttempts; ++attempt) {
        if (quiet_run("pgrep -x hostapd") != Result::success) {
            return Result::success;
        }
        vTaskDelay(pdMS_TO_TICKS(kInterfacePollDelayMs));
    }
    ESP_LOGW(kTag, "hostapd did not stop cleanly");
    return Result::failure;
}

[[nodiscard]] Result stop_access_point() noexcept
{
    State& state = mutable_state();
    if (state.access_point_running == Active::inactive) {
        return Result::success;
    }
    if (terminate_hostapd() != Result::success) {
        ESP_LOGW(kTag, "hostapd did not stop cleanly");
    }
    state.access_point_running = Active::inactive;
    state.access_point_broadcasts_station = Active::inactive;
    post_wifi_event(WIFI_EVENT_AP_STOP);
    return Result::success;
}

// Stop wpa_supplicant and wait for it to release the control interface.
// `wpa_cli terminate` only asks the daemon to exit; launching the
// replacement before it unlinks its socket fails the new supplicant with
// `ctrl_iface exists and seems to be in use` (seen on the Bucket 6
// restart-on-boot run, where the old supplicant had been scanning for a
// long while and was slow to exit). Escalate to SIGTERM, then remove any
// stale socket left by an unclean exit. Container-local by construction:
// `pgrep` here only sees this container's processes.
[[nodiscard]] Result wait_supplicant_exited() noexcept
{
    for (int attempt = 0; attempt < kInterfacePollAttempts; ++attempt) {
        if (quiet_run("pgrep -x wpa_supplicant") != Result::success) {
            return Result::success;
        }
        vTaskDelay(pdMS_TO_TICKS(kInterfacePollDelayMs));
    }
    return Result::failure;
}

[[nodiscard]] Result terminate_supplicant() noexcept
{
    if (quiet_run(wpa_cli_command("terminate")) != Result::success) {
        ESP_LOGW(kTag, "wpa_supplicant did not stop cleanly");
    }
    if (wait_supplicant_exited() != Result::success) {
        if (quiet_run("pkill -x wpa_supplicant") != Result::success) {
            ESP_LOGW(kTag, "wpa_supplicant did not stop cleanly");
        }
        if (wait_supplicant_exited() != Result::success) {
            ESP_LOGW(kTag, "wpa_supplicant did not stop cleanly");
            return Result::failure;
        }
    }
    Text remove_socket{"rm -f "};
    remove_socket += kSupplicantControl;
    remove_socket += '/';
    remove_socket += kStationInterface;
    if (quiet_run(remove_socket) != Result::success) {
        ESP_LOGW(kTag, "stale supplicant socket not removed");
    }
    return Result::success;
}

[[nodiscard]] Result stop_station() noexcept
{
    State& state = mutable_state();
    if (state.station_running == Active::inactive) {
        return Result::success;
    }
    if (terminate_supplicant() != Result::success) {
        return Result::failure;
    }
    state.station_running = Active::inactive;
    post_station_disconnected();
    return Result::success;
}

[[nodiscard]] Result launch_access_point(
    wifi_ap_config_t const& config) noexcept
{
    State& state = mutable_state();

    // Simulator-only divergence: while a station is configured, this single
    // BSS broadcasts the fixed simulator credentials (`kStationBssSsid` /
    // `kStationBssPassword` in `esp_wifi_hwsim.hpp`), not the AP
    // SSID/password, on the configured AP channel. The virtual station
    // associates only when the typed station credentials match those fixed
    // values, so a wrong SSID or password genuinely fails to associate.
    bool const station_bss =
        state.station_configured == Active::active &&
        !to_string_truncated(state.station_config.ssid,
                             sizeof(state.station_config.ssid))
             .empty();
    Text const ssid =
        station_bss ? Text{kStationBssSsid}
                    : to_string_truncated(config.ssid, sizeof(config.ssid));
    if (has_line_break(ssid)) {
        ESP_LOGE(kTag, "AP SSID contains a line break");
        return Result::failure;
    }

    Text body{"interface="};
    body += kAccessPointInterface;
    body += "\ndriver=nl80211\nctrl_interface=";
    body += kHostapdControl;
    body += "\nssid=";
    body += ssid.c_str();
    body += "\nhw_mode=g\nchannel=";
    utility::append_uint(body, config.channel);
    body += "\nmax_num_sta=";
    utility::append_uint(body, config.max_connection);
    body += "\nignore_broadcast_ssid=";
    utility::append_uint(
        body, config.ssid_hidden == 0 ? std::uint8_t{0} : std::uint8_t{1});
    body += "\n";

    Text const password =
        station_bss
            ? Text{kStationBssPassword}
            : to_string_truncated(config.password, sizeof(config.password));
    if (!password.empty()) {
        if (has_line_break(password)) {
            ESP_LOGE(kTag, "AP password contains a line break");
            return Result::failure;
        }
        body += "wpa=2\nwpa_passphrase=";
        body += password.c_str();
        body += "\nwpa_key_mgmt=WPA-PSK\nrsn_pairwise=CCMP\n";
    }

    if (write_config(kHostapdConfig, body) != Result::success) {
        return Result::failure;
    }
    Text hostapd_command{"hostapd -B -t "};
    hostapd_command += kHostapdConfig;
    if (run(hostapd_command) != Result::success) {
        return Result::failure;
    }
    // Wait a bit to give the kernel a chance to perform the updates.
    vTaskDelay(pdMS_TO_TICKS(300));
    state.access_point_running = Active::active;
    state.access_point_broadcasts_station =
        station_bss ? Active::active : Active::inactive;
    ++state.access_point_starts;
    post_wifi_event(WIFI_EVENT_AP_START);
    return Result::success;
}

[[nodiscard]] Result start_access_point(wifi_ap_config_t const& config) noexcept
{
    if (stop_access_point() != Result::success) {
        return Result::failure;
    }
    return launch_access_point(config);
}

// Terminate and relaunch hostapd onto the fixed station BSS without posting
// `AP_STOP`: this runs from `esp_wifi_set_config(WIFI_IF_STA)` on the
// reconfigure path, where `WifiRadio` leaves the AP untouched and its
// monitor would abort on an unexpected `AP_STOP`. `launch_access_point()`
// still posts `AP_START`, which the wrapper accepts while the AP is enabled.
[[nodiscard]] Result restart_access_point_bss() noexcept
{
    State& state = mutable_state();
    if (terminate_hostapd() != Result::success) {
        return Result::failure;
    }
    state.access_point_running = Active::inactive;
    state.access_point_broadcasts_station = Active::inactive;
    return launch_access_point(state.ap_config);
}

[[nodiscard]] Result start_station(wifi_sta_config_t const& config) noexcept
{
    State& state = mutable_state();
    if (stop_station() != Result::success) {
        return Result::failure;
    }

    Text const ssid = to_string_truncated(config.ssid, sizeof(config.ssid));
    Text const password =
        to_string_truncated(config.password, sizeof(config.password));
    if (has_line_break(ssid) || has_line_break(password)) {
        ESP_LOGE(kTag, "station credentials contain a line break");
        return Result::failure;
    }

    // No `ctrl_interface_group`: the hwsim flow runs as the work tree's owner,
    // so wpa_supplicant cannot chown the control socket to group 0. Left
    // unset, it keeps the caller's group, which wpa_cli shares.
    Text body{"ctrl_interface="};
    body += kSupplicantControl;
    body += "\nupdate_config=1\nnetwork={\n    ssid=\"";
    Text const escaped_ssid = quoted(ssid);
    body += escaped_ssid.c_str();
    body += "\"\n";
    if (password.empty()) {
        body += "    key_mgmt=NONE\n";
    } else {
        Text const escaped_password = quoted(password);
        body += "    psk=\"";
        body += escaped_password.c_str();
        body += "\"\n    key_mgmt=WPA-PSK\n";
    }
    // No scan_freq restriction: the station must find the BSS on the AP
    // channel wherever it is. Unrestricted scanning took 9.7 s from
    // supplicant start on channel 6 in the Linux Mint Bucket 1 spike,
    // inside the poll budget at `kAssociationAttempts`.
    body += "}\n";

    if (write_config(kSupplicantConfig, body) != Result::success) {
        return Result::failure;
    }
    Text supplicant_command{"wpa_supplicant -B -i "};
    supplicant_command += kStationInterface;
    supplicant_command += " -D nl80211 -c ";
    supplicant_command += kSupplicantConfig;
    if (run(supplicant_command) != Result::success) {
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
    if (detail::terminate_hostapd() != detail::Result::success) {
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
                thermo::hwsim::detail::ip_link_command(
                    thermo::hwsim::detail::kAccessPointInterface)) ==
                thermo::hwsim::detail::Result::success &&
            thermo::hwsim::detail::quiet_run(
                thermo::hwsim::detail::ip_link_command(
                    thermo::hwsim::detail::kStationInterface)) ==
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
    thermo::hwsim::detail::Text mkdir_command{"mkdir -p "};
    mkdir_command += thermo::hwsim::detail::kScratchDir;
    mkdir_command += "/hostapd ";
    mkdir_command += thermo::hwsim::detail::kScratchDir;
    mkdir_command += "/supplicant";
    if (thermo::hwsim::detail::quiet_run(mkdir_command) !=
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
        // A newly configured station needs the fixed station BSS up before
        // its supplicant starts. This fires with the driver running
        // (reconfigure) and with it stopped (apply_interfaces, where the
        // AP daemon keeps running across the stop and would otherwise
        // keep broadcasting the AP credentials). When no AP daemon is up
        // yet, the AP launch on start picks the station BSS up from the
        // stored config.
        if (state.access_point_running == thermo::hwsim::Active::active &&
            state.access_point_configured == thermo::hwsim::Active::active &&
            state.access_point_broadcasts_station ==
                thermo::hwsim::Active::inactive &&
            conf->sta.ssid[0] != '\0' &&
            thermo::hwsim::detail::restart_access_point_bss() !=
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
    if (thermo::hwsim::detail::quiet_run(thermo::hwsim::detail::wpa_cli_command(
            "disconnect")) != thermo::hwsim::detail::Result::success) {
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
    if (thermo::hwsim::detail::quiet_run(thermo::hwsim::detail::wpa_cli_command(
            "reconnect")) != thermo::hwsim::detail::Result::success) {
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
    std::memcpy(ap_info->bssid, thermo::hwsim::detail::kSyntheticStationBssid,
                6);
    std::uint8_t const ap_channel = state.ap_config.channel;
    ap_info->primary = ap_channel == 0
                           ? thermo::hwsim::detail::kDefaultStationChannel
                           : ap_channel;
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

extern "C" esp_err_t esp_netif_dhcpc_stop(esp_netif_t* esp_netif)
{
    if (esp_netif !=
        reinterpret_cast<esp_netif_t*>(&thermo::hwsim::detail::station_netif)) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = thermo::hwsim::detail::mutable_state();
    ++state.dhcpc_stop_calls;
    if (state.station_dhcpc_status == ESP_NETIF_DHCP_STOPPED) {
        return ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED;
    }
    state.station_dhcpc_status = ESP_NETIF_DHCP_STOPPED;
    return ESP_OK;
}

extern "C" esp_err_t esp_netif_dhcpc_start(esp_netif_t* esp_netif)
{
    if (esp_netif !=
        reinterpret_cast<esp_netif_t*>(&thermo::hwsim::detail::station_netif)) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = thermo::hwsim::detail::mutable_state();
    ++state.dhcpc_start_calls;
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
    auto& state = thermo::hwsim::detail::mutable_state();
    if (esp_netif ==
        reinterpret_cast<esp_netif_t*>(&thermo::hwsim::detail::ap_netif)) {
        thermo::hwsim::detail::g_ap_ip_info = *ip_info;
        return ESP_OK;
    }
    if (esp_netif ==
        reinterpret_cast<esp_netif_t*>(&thermo::hwsim::detail::station_netif)) {
        ++state.set_station_ip_info_calls;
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
        esp_netif != reinterpret_cast<esp_netif_t*>(
                         &thermo::hwsim::detail::station_netif)) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = thermo::hwsim::detail::mutable_state();
    ++state.set_station_dns_info_calls;
    state.station_dns_info = *dns;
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
        *ip_info = thermo::hwsim::state().station_ip_info;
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
