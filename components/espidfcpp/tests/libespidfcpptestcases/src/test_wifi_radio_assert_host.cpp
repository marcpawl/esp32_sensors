// Linux-only abort cases for WiFi init and teardown.
//
// Each case forks and execs the standalone wifi_radio_assert program, so an
// expected abort cannot take down the Unity runner. The process helpers are not
// available on the chip, which links only test_wifi.cpp.
#include "assert_unity_support.hpp"
#include "unity.h"

namespace {

const assert_test_support::AssertProgramPath& assert_program()
{
    static const auto path =
        assert_test_support::assert_program_path("wifi_radio_assert");
    return path;
}

}  // namespace

TEST_CASE("espidfcpp WifiRadio: an init that cannot install the driver aborts",
          "[espidfcpp_wifi][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "init_failure"));
}

TEST_CASE("espidfcpp WifiRadio: an init that cannot create the AP netif aborts",
          "[espidfcpp_wifi][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "ap_netif_creation_failure"));
}

TEST_CASE(
    "espidfcpp WifiRadio: an init that cannot create the station netif aborts",
    "[espidfcpp_wifi][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "station_netif_creation_failure"));
}

TEST_CASE("espidfcpp WifiRadio: a destructor that cannot stop aborts",
          "[espidfcpp_wifi][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "stop_failure"));
}

TEST_CASE("espidfcpp WifiRadio: a destructor that cannot deinitialize aborts",
          "[espidfcpp_wifi][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "deinit_failure"));
}

TEST_CASE("espidfcpp WifiRadio: a disconnect while starting aborts",
          "[espidfcpp_wifi][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "start_station_disconnect_failure"));
}

TEST_CASE("espidfcpp WifiRadio: a disconnect while stopping aborts",
          "[espidfcpp_wifi][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "stop_station_disconnect_failure"));
}

TEST_CASE("espidfcpp WifiRadio: waiting without an AP aborts",
          "[espidfcpp_wifi][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "wait_without_ap"));
}

TEST_CASE("espidfcpp WifiRadio: a suppressed AP start aborts the wait",
          "[espidfcpp_wifi][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "wait_suppressed_start"));
}

TEST_CASE("espidfcpp WifiRadio: DHCP not started aborts the wait",
          "[espidfcpp_wifi][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "wait_dhcp_not_started"));
}

TEST_CASE("espidfcpp WifiRadio: a zero-timeout wait aborts before settling",
          "[espidfcpp_wifi][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "wait_before_settle"));
}

TEST_CASE("espidfcpp WifiRadio: an unexpected AP stop aborts",
          "[espidfcpp_wifi][assert]")
{
    TEST_ASSERT_TRUE(assert_test_support::assert_program_aborted(
        assert_program(), "unexpected_ap_stop"));
}
