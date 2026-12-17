// Tests for the retained RTC data value (§5).
#include "logic/rtc_data.hpp"
#include "unity.h"

#include <cstdint>
#include <type_traits>
#include <variant>

using thermo::logic::RtcData;

static_assert(std::is_trivially_copyable_v<RtcData>);
static_assert(RtcData{} == RtcData{});

TEST_CASE("rtc data: defaults to not stored and no sync", "[rtc_data]")
{
    RtcData const data;
    TEST_ASSERT_TRUE(std::holds_alternative<RtcData::NotStored>(data.ap));
    TEST_ASSERT_EQUAL_UINT32(0, data.ntp_time);
}

TEST_CASE("rtc data: stores the learned AP and NTP time", "[rtc_data]")
{
    RtcData::Valid const valid{{0x10, 0x20, 0x30, 0x40, 0x50, 0x60}, 11};
    RtcData data;
    data.ap = valid;
    data.ntp_time = 1780000000U;

    RtcData const copy = data;
    auto const* ap = std::get_if<RtcData::Valid>(&copy.ap);
    TEST_ASSERT_NOT_NULL(ap);
    TEST_ASSERT_EQUAL_UINT8(11, ap->channel);
    for (std::size_t index = 0; index < ap->bssid.size(); ++index) {
        TEST_ASSERT_EQUAL_UINT8(valid.bssid[index], ap->bssid[index]);
    }
    TEST_ASSERT_EQUAL_UINT32(1780000000U, copy.ntp_time);
}

TEST_CASE("rtc data: an invalid AP keeps the NTP time", "[rtc_data]")
{
    RtcData data;
    data.ap = RtcData::NotValid{};
    data.ntp_time = 42U;

    TEST_ASSERT_TRUE(std::holds_alternative<RtcData::NotValid>(data.ap));
    TEST_ASSERT_EQUAL_UINT32(42U, data.ntp_time);
}
