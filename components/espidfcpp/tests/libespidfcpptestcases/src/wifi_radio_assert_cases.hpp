// Shared assert-trigger cases for thermo::espidfcpp::WifiRadio.
//
// The triggers make the driver fail where the wrapper cannot report it, so the
// process aborts. They are compiled into the standalone `wifi_radio_assert`
// program and forked by the Unity cases, which confirm the child aborted.
//
// `init()` also aborts when `esp_netif_init` or `esp_event_loop_create_default`
// fails, but those symbols come from ESP-IDF's linux port rather than this
// stub, so the host cannot inject a failure without replacing a whole archive
// object. The three init triggers below cover the failures this stub owns.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <array>
#include <chrono>
#include <span>

#include "assert_test_support.hpp"
#include "espidfcpp/wifi.hpp"
#include "hal_stub/esp_wifi_stub.hpp"

namespace wifi_radio_assert_cases {

using assert_test_support::Case;

// Init cannot install the driver, so it logs and aborts.
inline void init_failure()
{
    thermo::wifi_stub::reset();
    thermo::wifi_stub::fail_init();
    thermo::espidfcpp::WifiRadio radio;
    radio.init();
}

// Init cannot create the default AP interface, so it logs and aborts.
inline void ap_netif_creation_failure()
{
    thermo::wifi_stub::reset();
    thermo::wifi_stub::fail_create_ap_netif();
    thermo::espidfcpp::WifiRadio radio;
    radio.init();
}

// Init cannot create the default station interface, so it logs and aborts.
inline void station_netif_creation_failure()
{
    thermo::wifi_stub::reset();
    thermo::wifi_stub::fail_create_station_netif();
    thermo::espidfcpp::WifiRadio radio;
    radio.init();
}

// The destructor cannot stop the driver, so it logs and aborts.
inline void stop_failure()
{
    thermo::wifi_stub::reset();
    thermo::wifi_stub::fail_stop();
    thermo::espidfcpp::WifiRadio radio;
    radio.init();
}

// The destructor cannot deinitialize the driver, so it logs and aborts.
inline void deinit_failure()
{
    thermo::wifi_stub::reset();
    thermo::wifi_stub::fail_deinit();
    thermo::espidfcpp::WifiRadio radio;
    radio.init();
}

inline thermo::espidfcpp::StationConfig station_config()
{
    thermo::espidfcpp::StationConfig config;
    config.ssid = "home-net";
    return config;
}

// Starting the station disconnects first; a failure there is fatal.
inline void start_station_disconnect_failure()
{
    thermo::wifi_stub::reset();
    thermo::espidfcpp::WifiRadio radio;
    radio.init();
    thermo::wifi_stub::fail_disconnect();
    (void)radio.start_station(station_config());
}

// Stopping the station disconnects first; a failure there is fatal too.
inline void stop_station_disconnect_failure()
{
    thermo::wifi_stub::reset();
    thermo::espidfcpp::WifiRadio radio;
    radio.init();
    (void)radio.start_station(station_config());
    thermo::wifi_stub::fail_disconnect();
    (void)radio.stop_station();
}

inline thermo::espidfcpp::AccessPointConfig ap_config()
{
    thermo::espidfcpp::AccessPointConfig config;
    config.ssid = "ESP32-Thermo-TEST";
    config.password = "configme123";
    return config;
}

// No AP was ever started: the predicate is false, so the wait aborts.
inline void wait_without_ap()
{
    thermo::wifi_stub::reset();
    thermo::espidfcpp::WifiRadio radio;
    radio.init();
    radio.wait_until_ap_ready(std::chrono::milliseconds{0});
}

// The driver suppressed AP_START, so readiness never arrives.
inline void wait_suppressed_start()
{
    thermo::wifi_stub::reset();
    thermo::espidfcpp::WifiRadio radio;
    radio.init();
    thermo::wifi_stub::suppress_ap_start_event();
    (void)radio.start_ap(ap_config());
    radio.wait_until_ap_ready(std::chrono::milliseconds{0});
}

// The event arrived but DHCP stayed in INIT, so the predicate is incomplete.
inline void wait_dhcp_not_started()
{
    thermo::wifi_stub::reset();
    thermo::espidfcpp::WifiRadio radio;
    radio.init();
    thermo::wifi_stub::suppress_wifi_events();
    (void)radio.start_ap(ap_config());
    thermo::wifi_stub::leave_dhcp_not_started();
    thermo::wifi_stub::deliver_ap_start();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_START);
    radio.wait_until_ap_ready(std::chrono::milliseconds{0});
}

// The predicate is true, but a zero timeout cannot satisfy the settle window.
inline void wait_before_settle()
{
    thermo::wifi_stub::reset();
    thermo::espidfcpp::WifiRadio radio;
    radio.init();
    thermo::wifi_stub::suppress_wifi_events();
    (void)radio.start_ap(ap_config());
    thermo::wifi_stub::deliver_ap_start();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_START);
    radio.wait_until_ap_ready(std::chrono::milliseconds{0});
}

// A ready AP stops without an intentional transition: the monitor aborts.
inline void unexpected_ap_stop()
{
    thermo::wifi_stub::reset();
    thermo::espidfcpp::WifiRadio radio;
    radio.init();
    thermo::wifi_stub::suppress_wifi_events();
    (void)radio.start_ap(ap_config());
    thermo::wifi_stub::deliver_ap_start();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_START);
    thermo::wifi_stub::deliver_ap_stop();
    radio.handle_wifi_event_for_test(WIFI_EVENT_AP_STOP);
}

inline constexpr std::array<Case, 12> kCases = {{
    {"init_failure", &init_failure},
    {"ap_netif_creation_failure", &ap_netif_creation_failure},
    {"station_netif_creation_failure", &station_netif_creation_failure},
    {"stop_failure", &stop_failure},
    {"deinit_failure", &deinit_failure},
    {"start_station_disconnect_failure", &start_station_disconnect_failure},
    {"stop_station_disconnect_failure", &stop_station_disconnect_failure},
    {"wait_without_ap", &wait_without_ap},
    {"wait_suppressed_start", &wait_suppressed_start},
    {"wait_dhcp_not_started", &wait_dhcp_not_started},
    {"wait_before_settle", &wait_before_settle},
    {"unexpected_ap_stop", &unexpected_ap_stop},
}};

// Read-only view over the case table.
inline constexpr std::span<const Case> cases() noexcept
{
    return kCases;
}

}  // namespace wifi_radio_assert_cases
