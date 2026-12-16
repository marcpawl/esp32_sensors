// Tests for the retained RTC data value and volatile store (§5).
#include "logic/rtc_data.hpp"
#include "unity.h"

#include <type_traits>

using thermo::logic::RtcData;
using thermo::logic::VolatileRtcDataStore;

static_assert(std::is_trivially_copyable_v<RtcData>);
static_assert(RtcData{} == RtcData{});
static_assert(!RtcData{}.valid);

TEST_CASE("rtc data: defaults to an invalid cache", "[rtc_data]")
{
    VolatileRtcDataStore store;
    RtcData const loaded = store.load();
    TEST_ASSERT_FALSE(loaded.valid);
    TEST_ASSERT_EQUAL_UINT8(0, loaded.channel);
    for (auto const byte : loaded.bssid) {
        TEST_ASSERT_EQUAL_UINT8(0, byte);
    }
}

TEST_CASE("rtc data: volatile store round-trips the learned AP", "[rtc_data]")
{
    VolatileRtcDataStore store;
    RtcData data;
    data.bssid = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    data.channel = 11;
    data.valid = true;

    store.store(data);
    RtcData const loaded = store.load();
    TEST_ASSERT_TRUE(loaded.valid);
    TEST_ASSERT_EQUAL_UINT8(11, loaded.channel);
    for (std::size_t index = 0; index < loaded.bssid.size(); ++index) {
        TEST_ASSERT_EQUAL_UINT8(data.bssid[index], loaded.bssid[index]);
    }
}
