// Tests for the number-to-text helpers.
#include "utility/to_string.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

#include "unity.h"
#include "utility/static_string.hpp"

namespace {

using thermo::utility::append_hex;
using thermo::utility::append_int;
using thermo::utility::append_uint;
using thermo::utility::static_string;

}  // namespace

TEST_CASE("to_string: unsigned values in every width", "[to_string]")
{
    static_string<32> out;
    append_uint(out, std::uint8_t{0});
    TEST_ASSERT_EQUAL_STRING("0", out.c_str());

    out.clear();
    append_uint(out, std::uint8_t{255});
    TEST_ASSERT_EQUAL_STRING("255", out.c_str());

    out.clear();
    append_uint(out, std::uint16_t{65535});
    TEST_ASSERT_EQUAL_STRING("65535", out.c_str());

    out.clear();
    append_uint(out, std::uint32_t{4294967295U});
    TEST_ASSERT_EQUAL_STRING("4294967295", out.c_str());

    out.clear();
    append_uint(out, std::uint64_t{18446744073709551615ULL});
    TEST_ASSERT_EQUAL_STRING("18446744073709551615", out.c_str());
}

TEST_CASE("to_string: signed values include the sign", "[to_string]")
{
    static_string<32> out;
    append_int(out, std::int32_t{-42});
    TEST_ASSERT_EQUAL_STRING("-42", out.c_str());

    out.clear();
    append_int(out, std::int32_t{42});
    TEST_ASSERT_EQUAL_STRING("42", out.c_str());

    out.clear();
    append_int(out, std::int8_t{-128});
    TEST_ASSERT_EQUAL_STRING("-128", out.c_str());

    out.clear();
    append_int(out, INT64_MIN);
    TEST_ASSERT_EQUAL_STRING("-9223372036854775808", out.c_str());
}

TEST_CASE("to_string: hexadecimal is uppercase and zero-padded", "[to_string]")
{
    static_string<32> out;
    append_hex(out, std::uint32_t{0});
    TEST_ASSERT_EQUAL_STRING("00000000", out.c_str());

    out.clear();
    append_hex(out, std::uint32_t{0x9ABCDEF0U});
    TEST_ASSERT_EQUAL_STRING("9ABCDEF0", out.c_str());

    out.clear();
    append_hex(out, std::uint64_t{0x0123456789ABCDEFULL});
    TEST_ASSERT_EQUAL_STRING("0123456789ABCDEF", out.c_str());

    out.clear();
    append_hex(out, std::uint8_t{0x0A});
    TEST_ASSERT_EQUAL_STRING("0A", out.c_str());
}

TEST_CASE("to_string: byte array hex is uppercase and zero-padded",
          "[to_string]")
{
    static_string<32> out;
    append_hex(out, std::array<std::byte, 4>{std::byte{0x28}, std::byte{0xFF},
                                             std::byte{0x0A}, std::byte{0x00}});
    TEST_ASSERT_EQUAL_STRING("28FF0A00", out.c_str());
}

TEST_CASE("to_string: appends after existing text", "[to_string]")
{
    static_string<32> out{"run="};
    append_uint(out, std::uint32_t{7});
    out.push_back(' ');
    append_int(out, std::int32_t{-3});
    TEST_ASSERT_EQUAL_STRING("run=7 -3", out.c_str());
}

// Compile-time use is part of the contract.
static_assert([] {
    static_string<16> out;
    append_uint(out, std::uint32_t{1234});
    append_int(out, std::int32_t{-5});
    return out.size() == 6;
}());
