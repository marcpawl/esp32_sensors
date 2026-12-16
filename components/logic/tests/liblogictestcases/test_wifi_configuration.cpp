// Host tests for applying persisted WiFi settings to `WifiRadio`.
//
// The linux WiFi driver fake records the wrapper's calls, so these cases check
// that the stored credentials and AP settings reach the driver and that an
// empty station SSID leaves the station down. They run only on the host, where
// `hal_stub` supplies the fake driver.

#include "logic/wifi_configuration.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#include "esp_wifi.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>
#include <type_traits>

#include "espidfcpp/wifi.hpp"
#include "espidfcpp/wifi_types.hpp"
#include "hal_stub/esp_wifi_stub.hpp"
#include "logic/configuration_data.hpp"
#include "unity.h"

namespace {

using thermo::espidfcpp::SsidVisibility;
using thermo::espidfcpp::WifiRadio;
using thermo::logic::ConfigurationData;
using thermo::logic::configure_wifi;

static_assert(std::is_same_v<ConfigurationData::AccessPoint,
                             thermo::espidfcpp::AccessPointConfig>);
static_assert(std::is_same_v<ConfigurationData::Station,
                             thermo::espidfcpp::StationConfig>);

constexpr char kApSsid[] = "Setup-AP";
constexpr char kApPassword[] = "setup-pass";
constexpr char kStationSsid[] = "Home-Network";
constexpr char kStationPassword[] = "home-secret";

void set_station_credentials(ConfigurationData& data, char const* ssid,
                             char const* password)
{
    data.wifi_.station_.ssid = ssid;
    data.wifi_.station_.password = password;
}

}  // namespace

TEST_CASE("wifi configuration: stored credentials and settings start the AP",
          "[wifi_configuration]")
{
    thermo::wifi_stub::reset();

    ConfigurationData data;
    data.wifi_.access_point_.ssid = kApSsid;
    data.wifi_.access_point_.password = kApPassword;
    data.wifi_.access_point_.channel = 6;
    data.wifi_.access_point_.max_connections = 2;
    data.wifi_.access_point_.visibility = SsidVisibility::hidden;
    WifiRadio radio;

    TEST_ASSERT_EQUAL(ESP_OK, configure_wifi(radio, data));

    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT32(1, state.init_calls);
    TEST_ASSERT_EQUAL_UINT32(1, state.set_ap_config_calls);
    TEST_ASSERT_EQUAL_STRING(
        kApSsid, reinterpret_cast<char const*>(state.ap_config.ssid));
    TEST_ASSERT_EQUAL_STRING(
        kApPassword, reinterpret_cast<char const*>(state.ap_config.password));
    TEST_ASSERT_EQUAL_INT(WIFI_AUTH_WPA2_PSK, state.ap_config.authmode);
    TEST_ASSERT_EQUAL_UINT8(6, state.ap_config.channel);
    TEST_ASSERT_EQUAL_UINT8(2, state.ap_config.max_connection);
    TEST_ASSERT_EQUAL_UINT8(1, state.ap_config.ssid_hidden);
    // The station interface is enabled up front, even without credentials.
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_APSTA, state.mode);
    TEST_ASSERT_TRUE(state.driver_state ==
                     thermo::wifi_stub::DriverState::started);
    TEST_ASSERT_EQUAL_UINT32(0, state.set_station_config_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state.connect_calls);
}

TEST_CASE("wifi configuration: a stored station joins alongside the AP",
          "[wifi_configuration]")
{
    thermo::wifi_stub::reset();

    ConfigurationData data;
    data.wifi_.access_point_.ssid = kApSsid;
    data.wifi_.access_point_.password = kApPassword;
    set_station_credentials(data, kStationSsid, kStationPassword);
    WifiRadio radio;

    TEST_ASSERT_EQUAL(ESP_OK, configure_wifi(radio, data));

    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT32(1, state.set_station_config_calls);
    TEST_ASSERT_EQUAL_STRING(
        kStationSsid, reinterpret_cast<char const*>(state.station_config.ssid));
    TEST_ASSERT_EQUAL_STRING(
        kStationPassword,
        reinterpret_cast<char const*>(state.station_config.password));
    TEST_ASSERT_EQUAL_UINT32(1, state.connect_calls);
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_APSTA, state.mode);
}

TEST_CASE("wifi configuration: an empty station SSID leaves an idle station",
          "[wifi_configuration]")
{
    thermo::wifi_stub::reset();

    ConfigurationData data;
    data.wifi_.access_point_.ssid = kApSsid;
    data.wifi_.station_.password = kStationPassword;
    WifiRadio radio;

    TEST_ASSERT_EQUAL(ESP_OK, configure_wifi(radio, data));

    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT32(0, state.set_station_config_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state.connect_calls);
    // The interface is enabled for a later test, but it never connects.
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_APSTA, state.mode);
    TEST_ASSERT_TRUE(radio.station_snapshot().status ==
                     thermo::espidfcpp::StationStatus::down);
}

TEST_CASE(
    "wifi configuration: both addressing toggles off leave an idle station",
    "[wifi_configuration]")
{
    thermo::wifi_stub::reset();

    ConfigurationData data;
    data.wifi_.access_point_.ssid = kApSsid;
    data.wifi_.access_point_.password = kApPassword;
    set_station_credentials(data, kStationSsid, kStationPassword);
    data.addressing_.static_ip_enabled_ = false;
    data.addressing_.dhcp_enabled_ = false;
    WifiRadio radio;

    TEST_ASSERT_EQUAL(ESP_OK, configure_wifi(radio, data));

    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT32(0, state.set_station_config_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state.connect_calls);
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_APSTA, state.mode);
}

TEST_CASE("wifi configuration: an oversized password is rejected",
          "[wifi_configuration]")
{
    thermo::wifi_stub::reset();

    ConfigurationData data;
    data.wifi_.access_point_.ssid = kApSsid;
    for (std::size_t i = 0; i <= thermo::espidfcpp::kMaxPasswordLength; ++i) {
        data.wifi_.access_point_.password.push_back('p');
    }
    WifiRadio radio;

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, configure_wifi(radio, data));
    TEST_ASSERT_EQUAL_UINT32(0, thermo::wifi_stub::state().init_calls);
}
