// Host tests for `simulator::VolatileRtcDataStore` (§5).
#include "unity.h"
#include "unity_test_runner.h"

#include <cstdint>
#include <variant>

#include "simulator/volatile_rtc_data_store.hpp"

namespace {

using thermo::logic::RtcData;
using thermo::simulator::VolatileRtcDataStore;

}  // namespace

TEST_CASE("volatile rtc data store: starts not stored", "[rtc_data_store]")
{
    VolatileRtcDataStore store;
    TEST_ASSERT_TRUE(
        std::holds_alternative<RtcData::NotStored>(store.load().ap));
    TEST_ASSERT_EQUAL_UINT32(0, store.load().ntp_time);
}

TEST_CASE("volatile rtc data store: round-trips the learned AP",
          "[rtc_data_store]")
{
    VolatileRtcDataStore store;
    RtcData::Valid const valid{{0x10, 0x20, 0x30, 0x40, 0x50, 0x60}, 11};
    RtcData data;
    data.ap = valid;

    store.store(data);
    RtcData const loaded = store.load();
    auto const* ap = std::get_if<RtcData::Valid>(&loaded.ap);
    TEST_ASSERT_NOT_NULL(ap);
    TEST_ASSERT_EQUAL_UINT8(11, ap->channel);
    for (std::size_t index = 0; index < valid.bssid.size(); ++index) {
        TEST_ASSERT_EQUAL_UINT8(valid.bssid[index], ap->bssid[index]);
    }
}

TEST_CASE("volatile rtc data store: clearing leaves the NTP time",
          "[rtc_data_store]")
{
    VolatileRtcDataStore store;
    RtcData data;
    data.ap = RtcData::Valid{{}, 6};
    data.ntp_time = 1780000000U;
    store.store(data);

    data.ap = RtcData::NotValid{};
    store.store(data);

    RtcData const loaded = store.load();
    TEST_ASSERT_TRUE(std::holds_alternative<RtcData::NotValid>(loaded.ap));
    TEST_ASSERT_EQUAL_UINT32(1780000000U, loaded.ntp_time);
}
