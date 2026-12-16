// Tests for the WiFi vocabulary types (§3.2).
//
// The IPv4 formatter is target-neutral and `constexpr`, so these cases build
// for both the host and the chip, and the compile-time checks below fail the
// build if it stops being usable in a constant expression.
#include "espidfcpp/wifi_types.hpp"
#include "unity.h"

using thermo::espidfcpp::format_ipv4_address;
using thermo::espidfcpp::parse_ipv4_address;

static_assert(format_ipv4_address(0, 0, 0, 0) == "0.0.0.0");
static_assert(parse_ipv4_address("192.168.1.50").has_value());
static_assert(parse_ipv4_address("192.168.1.50")->at(0) == 192);
static_assert(parse_ipv4_address("192.168.1.50")->at(3) == 50);
static_assert(!parse_ipv4_address("").has_value());
static_assert(!parse_ipv4_address("192.168.01.1").has_value());
static_assert(!parse_ipv4_address("192.168.1.256").has_value());
static_assert(!parse_ipv4_address("192.168.1").has_value());
static_assert(!parse_ipv4_address(" 192.168.1.1").has_value());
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

TEST_CASE("espidfcpp wifi types: parses strict IPv4 dotted quads",
          "[espidfcpp_wifi]")
{
    auto const valid = parse_ipv4_address("10.0.0.255");
    TEST_ASSERT_TRUE(valid.has_value());
    TEST_ASSERT_EQUAL_UINT8(10, valid->at(0));
    TEST_ASSERT_EQUAL_UINT8(0, valid->at(1));
    TEST_ASSERT_EQUAL_UINT8(0, valid->at(2));
    TEST_ASSERT_EQUAL_UINT8(255, valid->at(3));

    TEST_ASSERT_FALSE(parse_ipv4_address("").has_value());
    TEST_ASSERT_FALSE(parse_ipv4_address("10.0.0").has_value());
    TEST_ASSERT_FALSE(parse_ipv4_address("10.0.0.1.2").has_value());
    TEST_ASSERT_FALSE(parse_ipv4_address("10.0.00.1").has_value());
    TEST_ASSERT_FALSE(parse_ipv4_address("10.0.0.256").has_value());
    TEST_ASSERT_FALSE(parse_ipv4_address("+10.0.0.1").has_value());
    TEST_ASSERT_FALSE(parse_ipv4_address("10.0.0.1 ").has_value());
}
