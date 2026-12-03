// Host tests for `espidfcpp::WifiRadio` (§3.2, §3.9).
//
// The ESP-IDF WiFi driver is not available on the `linux` target, so these
// cases link the mirrored driver in `hal_stub` and inspect the calls the
// wrapper makes. They cover direct construction, non-movability, init gating,
// AP/station configuration, mode selection, interface independence, empty-SSID
// rejection, failed starts that must not count as enabled, and the destructor's
// teardown.

#include "espidfcpp/wifi.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <concepts>
#include <cstdint>
#include <type_traits>

#include "hal_stub/esp_wifi_stub.hpp"
#include "unity.h"

namespace {

using thermo::espidfcpp::AccessPointConfig;
using thermo::espidfcpp::SsidPresence;
using thermo::espidfcpp::SsidVisibility;
using thermo::espidfcpp::StationConfig;
using thermo::espidfcpp::WifiRadio;

AccessPointConfig make_ap_config()
{
    AccessPointConfig config;
    config.ssid = "ESP32-Thermo-TEST";
    config.password = "configme123";
    config.channel = 6;
    config.max_connections = 2;
    config.visibility = SsidVisibility::visible;
    return config;
}

StationConfig make_station_config()
{
    StationConfig config;
    config.ssid = "home-net";
    config.password = "hunter2hunter2";
    return config;
}

static_assert(std::equality_comparable<StationConfig>);
static_assert(StationConfig{} == StationConfig{});

template<typename T>
concept HasCreate = requires { T::create(); };

}  // namespace

TEST_CASE("espidfcpp AccessPointConfig: uses the persisted defaults",
          "[espidfcpp_wifi]")
{
    AccessPointConfig const config;
    TEST_ASSERT_TRUE(config.ssid.empty());
    TEST_ASSERT_TRUE(config.password.empty());
    TEST_ASSERT_EQUAL_UINT8(1, config.channel);
    TEST_ASSERT_EQUAL_UINT8(4, config.max_connections);
    TEST_ASSERT_TRUE(config.visibility == SsidVisibility::visible);
}

TEST_CASE("espidfcpp WifiRadio: has no factory and is not movable",
          "[espidfcpp_wifi]")
{
    static_assert(!HasCreate<WifiRadio>);
    static_assert(std::default_initializable<WifiRadio>);
    static_assert(!std::is_copy_constructible_v<WifiRadio>);
    static_assert(!std::is_copy_assignable_v<WifiRadio>);
    static_assert(!std::is_move_constructible_v<WifiRadio>);
    static_assert(!std::is_move_assignable_v<WifiRadio>);
    TEST_PASS();
}

TEST_CASE("espidfcpp WifiRadio: init installs the driver", "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    TEST_ASSERT_EQUAL_UINT32(0, thermo::wifi_stub::state().init_calls);

    radio.init();
    TEST_ASSERT_EQUAL_UINT32(1, thermo::wifi_stub::state().init_calls);
    TEST_ASSERT_EQUAL_UINT32(1,
                             thermo::wifi_stub::state().create_ap_netif_calls);
    TEST_ASSERT_EQUAL_UINT32(
        1, thermo::wifi_stub::state().create_station_netif_calls);

    radio.init();
    TEST_ASSERT_EQUAL_UINT32(1, thermo::wifi_stub::state().init_calls);
}

TEST_CASE("espidfcpp WifiRadio: init configures the AP subnet",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();

    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT32(1, state.dhcps_stop_calls);
    TEST_ASSERT_EQUAL_UINT32(1, state.set_ap_ip_info_calls);
    TEST_ASSERT_EQUAL_UINT32(1, state.dhcps_start_calls);

    esp_netif_ip_info_t expected{};
    expected.ip.addr = ESP_IP4TOADDR(172, 168, 99, 1);
    expected.gw.addr = ESP_IP4TOADDR(172, 168, 99, 1);
    expected.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
    TEST_ASSERT_EQUAL_UINT32(expected.ip.addr, state.ap_ip_info.ip.addr);
    TEST_ASSERT_EQUAL_UINT32(expected.gw.addr, state.ap_ip_info.gw.addr);
    TEST_ASSERT_EQUAL_UINT32(expected.netmask.addr,
                             state.ap_ip_info.netmask.addr);
}

TEST_CASE("espidfcpp WifiRadio: methods before init fail", "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, radio.start_ap(make_ap_config()));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, radio.stop_ap());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      radio.start_station(make_station_config()));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, radio.stop_station());
}

TEST_CASE("espidfcpp WifiRadio: start_ap maps the configuration",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    AccessPointConfig const config = make_ap_config();

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(config));
    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT32(1, state.set_ap_config_calls);
    TEST_ASSERT_EQUAL_STRING("ESP32-Thermo-TEST", reinterpret_cast<char const*>(
                                                      state.ap_config.ssid));
    TEST_ASSERT_EQUAL_UINT8(17, state.ap_config.ssid_len);
    TEST_ASSERT_EQUAL_STRING(
        "configme123", reinterpret_cast<char const*>(state.ap_config.password));
    TEST_ASSERT_EQUAL_INT(WIFI_AUTH_WPA2_PSK, state.ap_config.authmode);
    TEST_ASSERT_EQUAL_UINT8(6, state.ap_config.channel);
    TEST_ASSERT_EQUAL_UINT8(2, state.ap_config.max_connection);
    TEST_ASSERT_EQUAL_UINT8(0, state.ap_config.ssid_hidden);
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_AP, state.mode);
    TEST_ASSERT_TRUE(state.driver_state ==
                     thermo::wifi_stub::DriverState::started);
}

TEST_CASE("espidfcpp WifiRadio: ap_ip_address reports the AP address",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, radio.ap_ip_address().error());

    radio.init();
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, radio.ap_ip_address().error());
    TEST_ASSERT_EQUAL_UINT32(0,
                             thermo::wifi_stub::state().get_ap_ip_info_calls);

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
    auto const address = radio.ap_ip_address();
    TEST_ASSERT_TRUE(address.has_value());
    TEST_ASSERT_EQUAL_STRING("172.168.99.1", address->c_str());
    TEST_ASSERT_EQUAL_UINT32(1,
                             thermo::wifi_stub::state().get_ap_ip_info_calls);

    TEST_ASSERT_EQUAL(ESP_OK, radio.stop_ap());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, radio.ap_ip_address().error());
}

TEST_CASE("espidfcpp WifiRadio: ap_ip_address reports a netif failure",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));

    thermo::wifi_stub::fail_get_ap_ip_info();
    auto const address = radio.ap_ip_address();
    TEST_ASSERT_FALSE(address.has_value());
    TEST_ASSERT_EQUAL(ESP_FAIL, address.error());
}

TEST_CASE("espidfcpp WifiRadio: an empty AP password selects open auth",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    AccessPointConfig config = make_ap_config();
    config.password.clear();

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(config));
    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_INT(WIFI_AUTH_OPEN, state.ap_config.authmode);
    TEST_ASSERT_EQUAL_UINT8(0, state.ap_config.ssid_hidden);
}

TEST_CASE("espidfcpp WifiRadio: hidden APs are marked hidden",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    AccessPointConfig config = make_ap_config();
    config.visibility = SsidVisibility::hidden;

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(config));
    TEST_ASSERT_EQUAL_UINT8(1,
                            thermo::wifi_stub::state().ap_config.ssid_hidden);
}

TEST_CASE("espidfcpp WifiRadio: start_station maps the configuration",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    StationConfig const config = make_station_config();

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(config));
    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT32(1, state.set_station_config_calls);
    TEST_ASSERT_EQUAL_STRING(
        "home-net", reinterpret_cast<char const*>(state.station_config.ssid));
    TEST_ASSERT_EQUAL_STRING(
        "hunter2hunter2",
        reinterpret_cast<char const*>(state.station_config.password));
    TEST_ASSERT_EQUAL_UINT32(1, state.connect_calls);
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_STA, state.mode);
}

TEST_CASE("espidfcpp WifiRadio: an empty station SSID is rejected",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    StationConfig const empty;
    TEST_ASSERT_TRUE(empty.ssid_presence() == SsidPresence::absent);

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, radio.start_station(empty));
    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT32(0, state.set_station_config_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state.connect_calls);
    TEST_ASSERT_TRUE(state.driver_state ==
                     thermo::wifi_stub::DriverState::stopped);
}

TEST_CASE("espidfcpp WifiRadio: AP and station can run together",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_APSTA, thermo::wifi_stub::state().mode);
}

TEST_CASE("espidfcpp WifiRadio: stopping one interface keeps the other",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));

    TEST_ASSERT_EQUAL(ESP_OK, radio.stop_station());
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_AP, thermo::wifi_stub::state().mode);

    TEST_ASSERT_EQUAL(ESP_OK, radio.stop_ap());
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_NULL, thermo::wifi_stub::state().mode);
    TEST_ASSERT_TRUE(thermo::wifi_stub::state().driver_state ==
                     thermo::wifi_stub::DriverState::stopped);
}

TEST_CASE("espidfcpp WifiRadio: destruction without init touches no driver",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    {
        WifiRadio const radio;
    }
    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT32(0, state.stop_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state.deinit_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state.destroy_ap_netif_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state.destroy_station_netif_calls);
}

TEST_CASE("espidfcpp WifiRadio: destruction deinitializes the driver",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    {
        WifiRadio radio;
        radio.init();
    }
    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT32(1, state.deinit_calls);
    // The stub rejects `esp_wifi_deinit` while the driver runs, so a cleared
    // flag proves the destructor stopped the driver first.
    TEST_ASSERT_FALSE(state.initialized);
    TEST_ASSERT_TRUE(state.driver_state ==
                     thermo::wifi_stub::DriverState::stopped);
    TEST_ASSERT_EQUAL_UINT32(1, state.destroy_ap_netif_calls);
    TEST_ASSERT_EQUAL_UINT32(1, state.destroy_station_netif_calls);
}

TEST_CASE("espidfcpp WifiRadio: destruction stops both running interfaces",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    {
        WifiRadio radio;
        radio.init();
        TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
        TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
        TEST_ASSERT_TRUE(thermo::wifi_stub::state().driver_state ==
                         thermo::wifi_stub::DriverState::started);
    }
    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_TRUE(state.driver_state ==
                     thermo::wifi_stub::DriverState::stopped);
    TEST_ASSERT_FALSE(state.initialized);
    TEST_ASSERT_EQUAL_UINT32(1, state.deinit_calls);
    TEST_ASSERT_EQUAL_UINT32(1, state.destroy_ap_netif_calls);
    TEST_ASSERT_EQUAL_UINT32(1, state.destroy_station_netif_calls);
}

TEST_CASE("espidfcpp WifiRadio: a failed AP start is not enabled",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    thermo::wifi_stub::fail_set_config();

    TEST_ASSERT_EQUAL(ESP_FAIL, radio.start_ap(make_ap_config()));

    // The failed AP must not join the next mode: only the station runs.
    thermo::wifi_stub::clear_failures();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_STA, thermo::wifi_stub::state().mode);
}

TEST_CASE("espidfcpp WifiRadio: a failed station start is not enabled",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    thermo::wifi_stub::fail_set_config();

    TEST_ASSERT_EQUAL(ESP_FAIL, radio.start_station(make_station_config()));

    thermo::wifi_stub::clear_failures();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_AP, thermo::wifi_stub::state().mode);
}

TEST_CASE("espidfcpp WifiRadio: a failed connect is not enabled",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    thermo::wifi_stub::fail_connect();

    TEST_ASSERT_EQUAL(ESP_FAIL, radio.start_station(make_station_config()));

    thermo::wifi_stub::clear_failures();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_AP, thermo::wifi_stub::state().mode);
}
