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

#include <chrono>
#include <concepts>
#include <cstdint>
#include <type_traits>

#include "hal_stub/esp_wifi_stub.hpp"
#include "unity.h"

namespace {

using thermo::espidfcpp::AccessPointConfig;
using thermo::espidfcpp::AddressingMode;
using thermo::espidfcpp::Bssid;
using thermo::espidfcpp::CachedAp;
using thermo::espidfcpp::SsidPresence;
using thermo::espidfcpp::SsidVisibility;
using thermo::espidfcpp::StationConfig;
using thermo::espidfcpp::StationStatus;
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

StationConfig make_static_station_config()
{
    StationConfig config = make_station_config();
    config.addressing.mode = AddressingMode::static_ip;
    config.addressing.ip = "192.168.1.50";
    config.addressing.gateway = "192.168.1.1";
    config.addressing.netmask = "255.255.255.0";
    config.addressing.dns = "192.168.1.53";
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

    // Credentials stay in RAM. The driver requires the storage request after
    // init, so init must come first and still precede the request.
    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT32(1, state.set_storage_calls);
    TEST_ASSERT_TRUE(state.storage == WIFI_STORAGE_RAM);
    TEST_ASSERT_LESS_THAN_UINT32(state.set_storage_order, state.init_order);

    radio.init();
    TEST_ASSERT_EQUAL_UINT32(1, state.init_calls);
    // A repeated init does not reinstall the driver, so it must not ask again.
    TEST_ASSERT_EQUAL_UINT32(1, state.set_storage_calls);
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

TEST_CASE("espidfcpp WifiRadio: a cached AP reaches the driver",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    StationConfig config = make_station_config();
    Bssid const bssid{0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    config.cached_ap = CachedAp{bssid, 6, true};

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(config));
    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT8(1, state.station_config.bssid_set);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(bssid.data(), state.station_config.bssid,
                                  bssid.size());
    TEST_ASSERT_EQUAL_UINT8(6, state.station_config.channel);

    // Reconfiguring passes the cache through the same path.
    Bssid const next_bssid{0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
    config.cached_ap = CachedAp{next_bssid, 11, true};
    TEST_ASSERT_EQUAL(ESP_OK, radio.reconfigure_station(config));
    TEST_ASSERT_EQUAL_UINT8(1, state.station_config.bssid_set);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(next_bssid.data(), state.station_config.bssid,
                                  next_bssid.size());
    TEST_ASSERT_EQUAL_UINT8(11, state.station_config.channel);
}

TEST_CASE("espidfcpp WifiRadio: no cached AP leaves a full scan",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    StationConfig const config = make_station_config();
    TEST_ASSERT_FALSE(config.cached_ap.valid);

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(config));
    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT8(0, state.station_config.bssid_set);
    TEST_ASSERT_EQUAL_UINT8(0, state.station_config.channel);

    TEST_ASSERT_EQUAL(ESP_OK, radio.reconfigure_station(config));
    TEST_ASSERT_EQUAL_UINT8(0, state.station_config.bssid_set);
    TEST_ASSERT_EQUAL_UINT8(0, state.station_config.channel);
}

TEST_CASE("espidfcpp WifiRadio: Static addressing stops DHCP and sets the IP",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    StationConfig const config = make_static_station_config();

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(config));
    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT32(1, state.dhcpc_stop_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state.dhcpc_start_calls);
    TEST_ASSERT_EQUAL_UINT32(1, state.set_station_ip_info_calls);
    TEST_ASSERT_EQUAL_UINT32(1, state.set_station_dns_info_calls);
    TEST_ASSERT_TRUE(state.dhcpc_stop_order < state.connect_order);
    TEST_ASSERT_TRUE(state.set_station_ip_info_order < state.connect_order);
    TEST_ASSERT_TRUE(state.set_station_dns_info_order < state.connect_order);
    TEST_ASSERT_EQUAL_UINT32(ESP_IP4TOADDR(192, 168, 1, 50),
                             state.station_ip_info.ip.addr);
    TEST_ASSERT_EQUAL_UINT32(ESP_IP4TOADDR(192, 168, 1, 1),
                             state.station_ip_info.gw.addr);
    TEST_ASSERT_EQUAL_UINT32(ESP_IP4TOADDR(255, 255, 255, 0),
                             state.station_ip_info.netmask.addr);
    TEST_ASSERT_EQUAL_UINT8(ESP_IPADDR_TYPE_V4, state.station_dns_info.ip.type);
    TEST_ASSERT_EQUAL_UINT32(ESP_IP4TOADDR(192, 168, 1, 53),
                             state.station_dns_info.ip.u_addr.ip4.addr);

    // Reconfiguring also applies static addressing before reconnecting.
    TEST_ASSERT_EQUAL(ESP_OK, radio.reconfigure_station(config));
    TEST_ASSERT_EQUAL_UINT32(2, state.dhcpc_stop_calls);
    TEST_ASSERT_EQUAL_UINT32(2, state.set_station_ip_info_calls);
    TEST_ASSERT_EQUAL_UINT32(2, state.set_station_dns_info_calls);
}

TEST_CASE("espidfcpp WifiRadio: DHCP addressing leaves the static IP alone",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    StationConfig const config = make_station_config();

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(config));
    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT32(0, state.dhcpc_stop_calls);
    TEST_ASSERT_EQUAL_UINT32(1, state.dhcpc_start_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state.set_station_ip_info_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state.set_station_dns_info_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state.station_ip_info.ip.addr);

    // Reconfiguring with DHCP does not install a static address either.
    TEST_ASSERT_EQUAL(ESP_OK, radio.reconfigure_station(config));
    TEST_ASSERT_EQUAL_UINT32(0, state.dhcpc_stop_calls);
    TEST_ASSERT_EQUAL_UINT32(2, state.dhcpc_start_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state.set_station_ip_info_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state.set_station_dns_info_calls);
}

TEST_CASE("espidfcpp WifiRadio: connected_ap_info reads the associated AP",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    Bssid const bssid{0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    thermo::wifi_stub::set_station_ap_info(bssid, 11);

    // Not associated yet: no AP info is reported.
    TEST_ASSERT_FALSE(radio.connected_ap_info().has_value());

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    thermo::wifi_stub::deliver_station_connected();
    thermo::wifi_stub::deliver_station_got_ip(192, 168, 1, 60);
    radio.handle_ip_event_for_test(192, 168, 1, 60);

    auto const info = radio.connected_ap_info();
    TEST_ASSERT_TRUE(info.has_value());
    TEST_ASSERT_TRUE(info->valid);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(bssid.data(), info->bssid.data(),
                                  bssid.size());
    TEST_ASSERT_EQUAL_UINT8(11, info->channel);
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

TEST_CASE("espidfcpp WifiRadio: configuration precedes the driver start",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
    auto const& after_ap = thermo::wifi_stub::state();
    TEST_ASSERT_LESS_THAN_UINT32(after_ap.start_order,
                                 after_ap.set_ap_config_order);
    TEST_ASSERT_LESS_THAN_UINT32(after_ap.set_ap_config_order,
                                 after_ap.set_mode_order);

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    auto const& after_station = thermo::wifi_stub::state();
    TEST_ASSERT_LESS_THAN_UINT32(after_station.start_order,
                                 after_station.set_ap_config_order);
    TEST_ASSERT_LESS_THAN_UINT32(after_station.start_order,
                                 after_station.set_station_config_order);
}

TEST_CASE("espidfcpp WifiRadio: wait_until_ap_ready observes a settled AP",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    thermo::wifi_stub::suppress_wifi_events();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
    thermo::wifi_stub::deliver_ap_start();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_START);

    auto const started = std::chrono::steady_clock::now();
    radio.wait_until_ap_ready(std::chrono::seconds{2});
    auto const elapsed = std::chrono::steady_clock::now() - started;

    // The predicate is already true, so only the 100 ms settle window delays
    // the return.
    TEST_ASSERT_GREATER_OR_EQUAL(
        std::chrono::milliseconds{90}.count(),
        std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count());
    TEST_ASSERT_TRUE(thermo::wifi_stub::state().ap_netif_up);
    TEST_ASSERT_EQUAL_INT(ESP_NETIF_DHCP_STARTED,
                          thermo::wifi_stub::state().dhcps_status);
}

TEST_CASE("espidfcpp WifiRadio: an AP stop clears readiness",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    thermo::wifi_stub::suppress_wifi_events();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
    thermo::wifi_stub::deliver_ap_start();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_START);

    // The station restart is an intentional transition: its AP_STOP must be
    // ignored by the monitor but still clear readiness.
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    thermo::wifi_stub::deliver_ap_stop();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_STOP);
    TEST_ASSERT_FALSE(thermo::wifi_stub::state().ap_netif_up);
    TEST_ASSERT_EQUAL_INT(ESP_NETIF_DHCP_STOPPED,
                          thermo::wifi_stub::state().dhcps_status);

    // A later start is the only thing that can satisfy the wait again.
    thermo::wifi_stub::deliver_ap_start();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_START);
    radio.wait_until_ap_ready(std::chrono::seconds{2});
    TEST_ASSERT_TRUE(thermo::wifi_stub::state().ap_netif_up);
}

TEST_CASE("espidfcpp WifiRadio: an AP stop before ready is ignored",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_STOP);
    TEST_PASS();
}

TEST_CASE("espidfcpp WifiRadio: the intentional AP lifecycle does not abort",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    thermo::wifi_stub::suppress_wifi_events();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
    thermo::wifi_stub::deliver_ap_start();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_START);

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    thermo::wifi_stub::deliver_ap_stop();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_STOP);
    thermo::wifi_stub::deliver_ap_start();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_START);

    TEST_ASSERT_EQUAL(ESP_OK, radio.stop_station());
    thermo::wifi_stub::deliver_ap_stop();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_STOP);
    thermo::wifi_stub::deliver_ap_start();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_START);

    TEST_ASSERT_EQUAL(ESP_OK, radio.stop_ap());
    // The tail of the intentional stop may still arrive after stop_ap().
    thermo::wifi_stub::deliver_ap_stop();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_STOP);
    TEST_PASS();
}

TEST_CASE("espidfcpp WifiRadio: a disarmed monitor ignores an AP stop",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    thermo::wifi_stub::suppress_wifi_events();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
    thermo::wifi_stub::deliver_ap_start();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_START);

    radio.disarm_ap_monitor();
    thermo::wifi_stub::deliver_ap_stop();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_STOP);
    TEST_PASS();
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

TEST_CASE(
    "espidfcpp WifiRadio: wait_until_station_ready needs a linked station",
    "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, radio.wait_until_station_ready(
                                                 std::chrono::milliseconds{0}));

    radio.init();
    TEST_ASSERT_EQUAL(ESP_ERR_TIMEOUT, radio.wait_until_station_ready(
                                           std::chrono::milliseconds{0}));

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    TEST_ASSERT_EQUAL(ESP_ERR_TIMEOUT, radio.wait_until_station_ready(
                                           std::chrono::milliseconds{0}));

    // Association without an address is still not ready.
    radio.handle_wifi_event_for_test(WIFI_EVENT_STA_CONNECTED);
    TEST_ASSERT_EQUAL(ESP_ERR_TIMEOUT, radio.wait_until_station_ready(
                                           std::chrono::milliseconds{0}));

    thermo::wifi_stub::deliver_station_got_ip(192, 168, 1, 30);
    radio.handle_ip_event_for_test(192, 168, 1, 30);
    TEST_ASSERT_EQUAL(
        ESP_OK, radio.wait_until_station_ready(std::chrono::milliseconds{0}));
}

TEST_CASE("espidfcpp WifiRadio: a lost link times the station wait out",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    thermo::wifi_stub::deliver_station_got_ip(192, 168, 1, 31);
    radio.handle_ip_event_for_test(192, 168, 1, 31);
    TEST_ASSERT_EQUAL(
        ESP_OK, radio.wait_until_station_ready(std::chrono::milliseconds{0}));

    radio.handle_wifi_event_for_test(WIFI_EVENT_STA_DISCONNECTED, 15);
    TEST_ASSERT_EQUAL(ESP_ERR_TIMEOUT, radio.wait_until_station_ready(
                                           std::chrono::milliseconds{0}));
}

TEST_CASE("espidfcpp WifiRadio: enable_station leaves the station idle",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_AP, thermo::wifi_stub::state().mode);

    TEST_ASSERT_EQUAL(ESP_OK, radio.enable_station());
    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_APSTA, state.mode);
    TEST_ASSERT_EQUAL_UINT32(0, state.set_station_config_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state.connect_calls);
    TEST_ASSERT_TRUE(radio.station_snapshot().status == StationStatus::down);

    // Enabling again is a no-op, not another driver restart.
    auto const stops = state.stop_calls;
    TEST_ASSERT_EQUAL(ESP_OK, radio.enable_station());
    TEST_ASSERT_EQUAL_UINT32(stops, state.stop_calls);
}

TEST_CASE("espidfcpp WifiRadio: reconfigure_station keeps the driver running",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
    TEST_ASSERT_EQUAL(ESP_OK, radio.enable_station());
    thermo::wifi_stub::deliver_ap_start();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_START);

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    // The station start restarts the driver; replay the AP tail it causes.
    thermo::wifi_stub::deliver_ap_stop();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_STOP);
    thermo::wifi_stub::deliver_ap_start();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_START);
    thermo::wifi_stub::deliver_station_got_ip(192, 168, 1, 40);
    radio.handle_ip_event_for_test(192, 168, 1, 40);
    TEST_ASSERT_TRUE(radio.station_snapshot().status ==
                     StationStatus::connected);

    auto const stops_before = thermo::wifi_stub::state().stop_calls;
    StationConfig next = make_station_config();
    next.ssid = "other-net";
    TEST_ASSERT_EQUAL(ESP_OK, radio.reconfigure_station(next));

    auto const& state = thermo::wifi_stub::state();
    TEST_ASSERT_EQUAL_UINT32(stops_before, state.stop_calls);
    TEST_ASSERT_TRUE(state.driver_state ==
                     thermo::wifi_stub::DriverState::started);
    TEST_ASSERT_EQUAL_INT(WIFI_MODE_APSTA, state.mode);
    TEST_ASSERT_TRUE(state.ap_netif_up);
    TEST_ASSERT_EQUAL_STRING(
        "other-net", reinterpret_cast<char const*>(state.station_config.ssid));
    TEST_ASSERT_TRUE(radio.station_snapshot().status ==
                     StationStatus::connecting);
}

TEST_CASE("espidfcpp WifiRadio: reconfigure_station needs an enabled station",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      radio.reconfigure_station(make_station_config()));

    radio.init();
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      radio.reconfigure_station(make_station_config()));

    TEST_ASSERT_EQUAL(ESP_OK, radio.enable_station());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      radio.reconfigure_station(StationConfig{}));
}

TEST_CASE("espidfcpp WifiRadio: a deliberate leave is not a dropout",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    thermo::wifi_stub::deliver_station_got_ip(192, 168, 1, 41);
    radio.handle_ip_event_for_test(192, 168, 1, 41);

    radio.handle_wifi_event_for_test(WIFI_EVENT_STA_DISCONNECTED,
                                     WIFI_REASON_ASSOC_LEAVE);
    auto const snapshot = radio.station_snapshot();
    TEST_ASSERT_TRUE(snapshot.status == StationStatus::connecting);
    TEST_ASSERT_TRUE(snapshot.ip.empty());
    TEST_ASSERT_EQUAL_UINT8(0, snapshot.disconnect_reason);
}

TEST_CASE("espidfcpp WifiRadio: station reconnect backs off",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    auto const connects_after_start = thermo::wifi_stub::state().connect_calls;

    radio.handle_wifi_event_for_test(WIFI_EVENT_STA_DISCONNECTED, 15);
    TEST_ASSERT_EQUAL_UINT32(0, radio.station_retry_attempts());
    TEST_ASSERT_EQUAL_INT(
        1000, static_cast<int>(radio.station_retry_delay().count()));
    std::uint32_t const first_deadline =
        radio.station_retry_deadline_ms_for_test();

    radio.service_station_retry_for_test(first_deadline - 1);
    TEST_ASSERT_EQUAL_UINT32(connects_after_start,
                             thermo::wifi_stub::state().connect_calls);
    TEST_ASSERT_EQUAL_UINT32(0, radio.station_retry_attempts());

    radio.service_station_retry_for_test(first_deadline);
    TEST_ASSERT_EQUAL_UINT32(connects_after_start + 1,
                             thermo::wifi_stub::state().connect_calls);
    TEST_ASSERT_EQUAL_UINT32(1, radio.station_retry_attempts());
    TEST_ASSERT_EQUAL_INT(
        2000, static_cast<int>(radio.station_retry_delay().count()));
    std::uint32_t const second_deadline =
        radio.station_retry_deadline_ms_for_test();
    TEST_ASSERT_EQUAL_UINT32(first_deadline + 1000, second_deadline);

    radio.service_station_retry_for_test(second_deadline);
    TEST_ASSERT_EQUAL_UINT32(2, radio.station_retry_attempts());
    TEST_ASSERT_EQUAL_INT(
        4000, static_cast<int>(radio.station_retry_delay().count()));
}

TEST_CASE("espidfcpp WifiRadio: station reconnect delay caps",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    radio.handle_wifi_event_for_test(WIFI_EVENT_STA_DISCONNECTED, 15);

    for (int step = 0; step < 8; ++step) {
        radio.service_station_retry_for_test(
            radio.station_retry_deadline_ms_for_test());
    }
    TEST_ASSERT_EQUAL_UINT32(8, radio.station_retry_attempts());
    TEST_ASSERT_EQUAL_INT(
        30'000, static_cast<int>(radio.station_retry_delay().count()));
}

TEST_CASE("espidfcpp WifiRadio: got-IP resets the reconnect backoff",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    radio.handle_wifi_event_for_test(WIFI_EVENT_STA_DISCONNECTED, 15);
    radio.service_station_retry_for_test(
        radio.station_retry_deadline_ms_for_test());
    TEST_ASSERT_EQUAL_UINT32(1, radio.station_retry_attempts());

    thermo::wifi_stub::deliver_station_got_ip(192, 168, 1, 50);
    radio.handle_ip_event_for_test(192, 168, 1, 50);
    TEST_ASSERT_EQUAL_UINT32(0, radio.station_retry_attempts());
    TEST_ASSERT_EQUAL_INT(
        0, static_cast<int>(radio.station_retry_delay().count()));

    // The next dropout starts from the first interval again.
    radio.handle_wifi_event_for_test(WIFI_EVENT_STA_DISCONNECTED, 15);
    TEST_ASSERT_EQUAL_INT(
        1000, static_cast<int>(radio.station_retry_delay().count()));
}

TEST_CASE("espidfcpp WifiRadio: an explicit start cancels the backoff",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    radio.handle_wifi_event_for_test(WIFI_EVENT_STA_DISCONNECTED, 15);
    std::uint32_t const deadline = radio.station_retry_deadline_ms_for_test();

    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    auto const connects = thermo::wifi_stub::state().connect_calls;
    radio.service_station_retry_for_test(deadline);
    TEST_ASSERT_EQUAL_UINT32(connects,
                             thermo::wifi_stub::state().connect_calls);
    TEST_ASSERT_EQUAL_UINT32(0, radio.station_retry_attempts());
}

TEST_CASE("espidfcpp WifiRadio: a deliberate leave arms no backoff",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    thermo::wifi_stub::deliver_station_got_ip(192, 168, 1, 51);
    radio.handle_ip_event_for_test(192, 168, 1, 51);

    radio.handle_wifi_event_for_test(WIFI_EVENT_STA_DISCONNECTED,
                                     WIFI_REASON_ASSOC_LEAVE);
    TEST_ASSERT_EQUAL_UINT32(0, radio.station_retry_attempts());
    TEST_ASSERT_EQUAL_UINT32(0, radio.station_retry_deadline_ms_for_test());
    auto const connects = thermo::wifi_stub::state().connect_calls;
    radio.service_station_retry_for_test(0);
    TEST_ASSERT_EQUAL_UINT32(connects,
                             thermo::wifi_stub::state().connect_calls);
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

TEST_CASE("espidfcpp WifiRadio: station snapshot follows the link",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    TEST_ASSERT_TRUE(radio.station_snapshot().status == StationStatus::down);

    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    TEST_ASSERT_TRUE(radio.station_snapshot().status ==
                     StationStatus::connecting);

    // Association alone is not a usable link.
    thermo::wifi_stub::deliver_station_connected();
    radio.handle_wifi_event_for_test(WIFI_EVENT_STA_CONNECTED);
    auto snapshot = radio.station_snapshot();
    TEST_ASSERT_TRUE(snapshot.status == StationStatus::connecting);
    TEST_ASSERT_TRUE(snapshot.ip.empty());

    thermo::wifi_stub::set_station_rssi(-42);
    thermo::wifi_stub::deliver_station_got_ip(192, 168, 1, 20);
    radio.handle_ip_event_for_test(192, 168, 1, 20);
    snapshot = radio.station_snapshot();
    TEST_ASSERT_TRUE(snapshot.status == StationStatus::connected);
    TEST_ASSERT_EQUAL_STRING("192.168.1.20", snapshot.ip.c_str());
    TEST_ASSERT_EQUAL_INT8(-42, snapshot.received_signal_strength_indicator);

    thermo::wifi_stub::deliver_station_disconnected(15);
    radio.handle_wifi_event_for_test(WIFI_EVENT_STA_DISCONNECTED, 15);
    snapshot = radio.station_snapshot();
    TEST_ASSERT_TRUE(snapshot.status == StationStatus::down);
    TEST_ASSERT_TRUE(snapshot.ip.empty());
    TEST_ASSERT_EQUAL_UINT8(15, snapshot.disconnect_reason);
    TEST_ASSERT_FALSE(radio.station_ap_not_found());

    thermo::wifi_stub::deliver_station_disconnected(WIFI_REASON_NO_AP_FOUND);
    radio.handle_wifi_event_for_test(WIFI_EVENT_STA_DISCONNECTED,
                                     WIFI_REASON_NO_AP_FOUND);
    TEST_ASSERT_TRUE(radio.station_ap_not_found());
}

TEST_CASE("espidfcpp WifiRadio: a station restart clears the old link",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    thermo::wifi_stub::deliver_station_got_ip(10, 0, 0, 7);
    radio.handle_ip_event_for_test(10, 0, 0, 7);
    TEST_ASSERT_TRUE(radio.station_snapshot().status ==
                     StationStatus::connected);

    // Restarting the station stops and restarts the driver, so the address
    // from the previous session must not be reported.
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    auto const snapshot = radio.station_snapshot();
    TEST_ASSERT_TRUE(snapshot.status == StationStatus::connecting);
    TEST_ASSERT_TRUE(snapshot.ip.empty());
}

TEST_CASE("espidfcpp WifiRadio: an all-zero got-IP is not connected",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    radio.handle_wifi_event_for_test(WIFI_EVENT_STA_CONNECTED);
    radio.handle_ip_event_for_test(0, 0, 0, 0);

    auto const snapshot = radio.station_snapshot();
    TEST_ASSERT_TRUE(snapshot.status == StationStatus::connecting);
    TEST_ASSERT_TRUE(snapshot.ip.empty());
}

TEST_CASE("espidfcpp WifiRadio: an AP restart clears station readiness",
          "[espidfcpp_wifi]")
{
    thermo::wifi_stub::reset();
    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_station(make_station_config()));
    thermo::wifi_stub::deliver_station_got_ip(192, 168, 1, 21);
    radio.handle_ip_event_for_test(192, 168, 1, 21);
    TEST_ASSERT_TRUE(radio.station_snapshot().status ==
                     StationStatus::connected);

    // Starting the AP again restarts the driver, which drops the station.
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_ap_config()));
    TEST_ASSERT_TRUE(radio.station_snapshot().status == StationStatus::down);
}
