// Tests for the retained RTC data value (§5).
#include "logic/rtc_data.hpp"
#include "unity.h"

#include <optional>
#include <type_traits>

using thermo::logic::RtcData;

static_assert(std::is_trivially_copyable_v<RtcData>);
static_assert(std::is_trivially_copyable_v<std::optional<RtcData>>);
static_assert(RtcData{} == RtcData{});

TEST_CASE("rtc data: defaults to zeroed fields", "[rtc_data]")
{
    RtcData const data;
    TEST_ASSERT_EQUAL_UINT8(0, data.channel);
    for (auto const byte : data.bssid) {
        TEST_ASSERT_EQUAL_UINT8(0, byte);
    }
}

TEST_CASE("rtc data: stores the learned AP fields", "[rtc_data]")
{
    RtcData data;
    data.bssid = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    data.channel = 11;

    RtcData const copy = data;
    TEST_ASSERT_EQUAL_UINT8(11, copy.channel);
    for (std::size_t index = 0; index < copy.bssid.size(); ++index) {
        TEST_ASSERT_EQUAL_UINT8(data.bssid[index], copy.bssid[index]);
    }
}
