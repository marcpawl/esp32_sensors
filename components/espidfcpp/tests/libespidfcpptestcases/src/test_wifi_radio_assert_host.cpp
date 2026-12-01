// Linux-only abort cases for WiFi teardown.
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
