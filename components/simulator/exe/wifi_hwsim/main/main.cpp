// Entry point for the opt-in Linux mac80211_hwsim WiFi integration.
//
// Calls the same `espidfcpp::WifiRadio` API as the firmware, but the project
// links `hal_hwsim` instead of the deterministic WiFi driver stub. The AP and
// station use two virtual radios so the host's real WiFi interface is never
// touched.
//
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#include "esp_log.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "espidfcpp/task.hpp"
#include "espidfcpp/wifi.hpp"
#include "espidfcpp/wifi_types.hpp"
#include "hal_hwsim/esp_wifi_hwsim.hpp"

namespace {

constexpr char kTag[] = "wifi_hwsim";
constexpr char kSsid[] = "thermo-hwsim-ap";
constexpr char kPassword[] = "thermo1234";

enum class Status : std::uint8_t { failure = 0, success };

[[nodiscard]] int log_to_stderr(const char* format, va_list args) noexcept
{
    return std::vfprintf(stderr, format, args);
}

[[nodiscard]] Status check(esp_err_t error, char const* operation) noexcept
{
    if (error == ESP_OK) {
        return Status::success;
    }
    ESP_LOGE(kTag, "%s failed: %s", operation, esp_err_to_name(error));
    return Status::failure;
}

}  // namespace

extern "C" void app_main(void)
{
    esp_log_set_vprintf(&log_to_stderr);
    esp_log_level_set("*", ESP_LOG_INFO);
    ESP_LOGI(kTag, "starting mac80211_hwsim AP and station");

    // Channel 6 (not the firmware default 1) proves the station finds the
    // adopted BSS with unrestricted scanning.
    thermo::espidfcpp::AccessPointConfig const access_point{
        .ssid = kSsid,
        .password = kPassword,
        .channel = 6,
        .max_connections = 4,
        .visibility = thermo::espidfcpp::SsidVisibility::visible,
    };

    // The station presents the fixed simulator BSS credentials, which
    // differ from the AP SSID/password above: association can only succeed
    // if the backend adopted them for its BSS. The env override simulates
    // a wrong typed password for the never-connects check; it is never
    // logged.
    thermo::espidfcpp::StationConfig station;
    station.ssid = thermo::hwsim::kStationBssSsid;
    char const* const station_password =
        std::getenv("THERMO_HWSIM_STATION_PASSWORD");
    station.password = station_password != nullptr
                           ? station_password
                           : thermo::hwsim::kStationBssPassword;

    thermo::espidfcpp::WifiRadio radio;
    radio.init();
    if (check(radio.start_ap(access_point), "start_ap") != Status::success) {
        std::exit(EXIT_FAILURE);
    }
    // As in Configure mode, a missing station must not hide AP readiness.
    if (check(radio.start_station(station), "start_station") !=
        Status::success) {
        ESP_LOGW(kTag, "station unavailable; continuing with the AP");
    }
    ESP_LOGI(kTag, "waiting for the SoftAP to become ready");
    radio.wait_until_ap_ready();
    ESP_LOGI(kTag, "SoftAP ready");

    char const* const death = std::getenv("THERMO_HWSIM_AP_DEATH");
    if (death != nullptr && death[0] != '\0' && death[0] != '0') {
        ESP_LOGI(kTag, "simulating an unexpected SoftAP stop");
        thermo::hwsim::simulate_access_point_death();
        for (;;) {
            thermo::espidfcpp::vTaskDelay(std::chrono::seconds{1});
        }
    }

    auto const& state = thermo::hwsim::state();
    ESP_LOGI(
        kTag,
        "radio up: mode=%d AP=%d station=%d AP starts=%u "
        "station starts=%u",
        static_cast<int>(state.mode),
        state.access_point_running == thermo::hwsim::Active::active ? 1 : 0,
        state.station_running == thermo::hwsim::Active::active ? 1 : 0,
        static_cast<unsigned>(state.access_point_starts),
        static_cast<unsigned>(state.station_starts));

    // Association events arrive asynchronously from `esp_wifi_connect()`, so
    // wait until the wrapper reports the station connected, then log the
    // same snapshot the Configure-mode connectivity test reads.
    auto const deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds{15};
    auto snapshot = radio.station_snapshot();
    while (snapshot.status != thermo::espidfcpp::StationStatus::connected &&
           std::chrono::steady_clock::now() < deadline) {
        thermo::espidfcpp::vTaskDelay(std::chrono::milliseconds{100});
        snapshot = radio.station_snapshot();
    }
    ESP_LOGI(kTag, "station snapshot: status=%d ip=%s rssi=%d",
             static_cast<int>(snapshot.status), snapshot.ip.c_str(),
             static_cast<int>(snapshot.received_signal_strength_indicator));
    if (snapshot.status != thermo::espidfcpp::StationStatus::connected) {
        ESP_LOGE(kTag, "station did not connect");
        std::exit(EXIT_FAILURE);
    }

    // The linux port keeps its scheduler alive after app_main returns. Leave
    // the daemons running, but let callers chain `iw` checks after this ELF.
    std::exit(EXIT_SUCCESS);
}
