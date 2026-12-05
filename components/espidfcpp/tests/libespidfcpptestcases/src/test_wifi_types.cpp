// Tests for the WiFi vocabulary types (§3.2).
//
// The IPv4 formatter is target-neutral and `constexpr`, so these cases build
// for both the host and the chip, and the compile-time checks below fail the
// build if it stops being usable in a constant expression.
#include "espidfcpp/wifi_types.hpp"
#include "unity.h"

using thermo::espidfcpp::format_ipv4_address;

static_assert(format_ipv4_address(0, 0, 0, 0) == "0.0.0.0");
static_assert(format_ipv4_address(127, 0, 0, 1) == "127.0.0.1");
static_assert(format_ipv4_address(172, 168, 99, 1) == "172.168.99.1");
static_assert(format_ipv4_address(255, 255, 255, 255) == "255.255.255.255");
// The longest dotted quad exactly fills the fixed-capacity string.
static_assert(format_ipv4_address(255, 255, 255, 255).size() == 15);

TEST_CASE("espidfcpp wifi types: formats IPv4 dotted quads", "[espidfcpp_wifi]")
{
    TEST_ASSERT_EQUAL_STRING("0.0.0.0",
                             format_ipv4_address(0, 0, 0, 0).c_str());
    TEST_ASSERT_EQUAL_STRING("10.0.0.255",
                             format_ipv4_address(10, 0, 0, 255).c_str());
    TEST_ASSERT_EQUAL_STRING("172.168.99.1",
                             format_ipv4_address(172, 168, 99, 1).c_str());
    TEST_ASSERT_EQUAL_STRING("255.255.255.255",
                             format_ipv4_address(255, 255, 255, 255).c_str());
}
