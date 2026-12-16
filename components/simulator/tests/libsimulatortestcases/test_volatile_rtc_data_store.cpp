// Host tests for `simulator::VolatileRtcDataStore` (§5).
#include "unity.h"
#include "unity_test_runner.h"

#include <cstdint>
#include <optional>

#include "simulator/volatile_rtc_data_store.hpp"

namespace {

using thermo::logic::RtcData;
using thermo::simulator::VolatileRtcDataStore;

}  // namespace

TEST_CASE("volatile rtc data store: starts empty", "[rtc_data_store]")
{
    VolatileRtcDataStore store;
    TEST_ASSERT_FALSE(store.load().has_value());
}

TEST_CASE("volatile rtc data store: round-trips the learned AP",
          "[rtc_data_store]")
{
    VolatileRtcDataStore store;
    RtcData data;
    data.bssid = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    data.channel = 11;

    store.store(data);
    std::optional<RtcData> const loaded = store.load();
    TEST_ASSERT_TRUE(loaded.has_value());
    TEST_ASSERT_EQUAL_UINT8(11, loaded->channel);
    for (std::size_t index = 0; index < loaded->bssid.size(); ++index) {
        TEST_ASSERT_EQUAL_UINT8(data.bssid[index], loaded->bssid[index]);
    }
}

TEST_CASE("volatile rtc data store: clearing removes the cache",
          "[rtc_data_store]")
{
    VolatileRtcDataStore store;
    RtcData data;
    data.channel = 6;
    store.store(data);
    store.store(std::nullopt);
    TEST_ASSERT_FALSE(store.load().has_value());
}
