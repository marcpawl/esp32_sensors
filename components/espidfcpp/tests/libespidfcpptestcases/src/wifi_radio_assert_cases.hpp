// Shared assert-trigger cases for thermo::espidfcpp::WifiRadio.
//
// The triggers make the driver fail where the wrapper cannot report it, so the
// process aborts. They are compiled into the standalone `wifi_radio_assert`
// program and forked by the Unity cases, which confirm the child aborted.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <array>
#include <span>

#include "assert_test_support.hpp"
#include "espidfcpp/wifi.hpp"
#include "hal_stub/esp_wifi_stub.hpp"

namespace wifi_radio_assert_cases {

using assert_test_support::Case;

// The destructor cannot stop the driver, so it logs and aborts.
inline void stop_failure()
{
    thermo::wifi_stub::reset();
    thermo::wifi_stub::fail_stop();
    thermo::espidfcpp::WifiRadio radio;
    (void)radio.init();
}

// The destructor cannot deinitialize the driver, so it logs and aborts.
inline void deinit_failure()
{
    thermo::wifi_stub::reset();
    thermo::wifi_stub::fail_deinit();
    thermo::espidfcpp::WifiRadio radio;
    (void)radio.init();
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
    (void)radio.init();
    thermo::wifi_stub::fail_disconnect();
    (void)radio.start_station(station_config());
}

// Stopping the station disconnects first; a failure there is fatal too.
inline void stop_station_disconnect_failure()
{
    thermo::wifi_stub::reset();
    thermo::espidfcpp::WifiRadio radio;
    (void)radio.init();
    (void)radio.start_station(station_config());
    thermo::wifi_stub::fail_disconnect();
    (void)radio.stop_station();
}

inline constexpr std::array<Case, 4> kCases = {{
    {"stop_failure", &stop_failure},
    {"deinit_failure", &deinit_failure},
    {"start_station_disconnect_failure", &start_station_disconnect_failure},
    {"stop_station_disconnect_failure", &stop_station_disconnect_failure},
}};

// Read-only view over the case table.
inline constexpr std::span<const Case> cases() noexcept
{
    return kCases;
}

}  // namespace wifi_radio_assert_cases
