// Tests for the host-only DS18B20 sensor registry and ROM derivation.
//
// The virtual 1-Wire transport is exercised through the unchanged wrapper in
// the simulator test suite; these cases pin the stub API itself: capacity,
// insertion order, updates, and the deterministic ROM ID.
#include "unity.h"
#include "unity_test_runner.h"

#include <array>
#include <cstdint>

#include "hal_stub/ds18b20_stub.hpp"

namespace {

using thermo::hal::stub::ds18b20_stub_add;
using thermo::hal::stub::ds18b20_stub_count;
using thermo::hal::stub::ds18b20_stub_device_id;
using thermo::hal::stub::ds18b20_stub_remove;
using thermo::hal::stub::ds18b20_stub_reset;
using thermo::hal::stub::ds18b20_stub_sensor;
using thermo::hal::stub::ds18b20_stub_set;
using thermo::hal::stub::Ds18b20TemperaturePresence;
using thermo::hal::stub::kDs18b20StubCapacity;

}  // namespace

TEST_CASE("ds18b20_stub: reset starts empty", "[ds18b20_stub]")
{
    ds18b20_stub_reset();
    TEST_ASSERT_EQUAL_UINT32(0, ds18b20_stub_count());
    TEST_ASSERT_NULL(ds18b20_stub_sensor(0));

    TEST_ASSERT_TRUE(ds18b20_stub_add(0x23));
    TEST_ASSERT_EQUAL_UINT32(1, ds18b20_stub_count());
    ds18b20_stub_reset();
    TEST_ASSERT_EQUAL_UINT32(0, ds18b20_stub_count());
    TEST_ASSERT_NULL(ds18b20_stub_sensor(0));
    TEST_ASSERT_NULL(ds18b20_stub_sensor(kDs18b20StubCapacity));
}

TEST_CASE("ds18b20_stub: add keeps insertion order and enforces capacity",
          "[ds18b20_stub]")
{
    ds18b20_stub_reset();
    TEST_ASSERT_TRUE(ds18b20_stub_add(0x23));
    TEST_ASSERT_TRUE(ds18b20_stub_add(0x03));
    TEST_ASSERT_TRUE(ds18b20_stub_add(0x0A));
    TEST_ASSERT_EQUAL_UINT32(3, ds18b20_stub_count());

    const auto* first = ds18b20_stub_sensor(0);
    const auto* second = ds18b20_stub_sensor(1);
    const auto* third = ds18b20_stub_sensor(2);
    TEST_ASSERT_NOT_NULL(first);
    TEST_ASSERT_NOT_NULL(second);
    TEST_ASSERT_NOT_NULL(third);
    TEST_ASSERT_EQUAL_UINT8(0x23, first->number);
    TEST_ASSERT_EQUAL_UINT8(0x03, second->number);
    TEST_ASSERT_EQUAL_UINT8(0x0A, third->number);
    TEST_ASSERT_EQUAL_INT16(0, first->temperature_centi);
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(Ds18b20TemperaturePresence::kUnknown),
        static_cast<int>(first->temperature_presence));

    TEST_ASSERT_FALSE(ds18b20_stub_add(0x23));
    TEST_ASSERT_FALSE(ds18b20_stub_add(0x11));
    TEST_ASSERT_EQUAL_UINT32(3, ds18b20_stub_count());
}

TEST_CASE("ds18b20_stub: remove closes the gap and keeps the order",
          "[ds18b20_stub]")
{
    ds18b20_stub_reset();
    TEST_ASSERT_TRUE(ds18b20_stub_add(0x01));
    TEST_ASSERT_TRUE(ds18b20_stub_add(0x02));
    TEST_ASSERT_TRUE(ds18b20_stub_add(0x03));

    TEST_ASSERT_TRUE(ds18b20_stub_remove(0x02));
    TEST_ASSERT_EQUAL_UINT32(2, ds18b20_stub_count());
    TEST_ASSERT_EQUAL_UINT8(0x01, ds18b20_stub_sensor(0)->number);
    TEST_ASSERT_EQUAL_UINT8(0x03, ds18b20_stub_sensor(1)->number);
    TEST_ASSERT_NULL(ds18b20_stub_sensor(2));

    TEST_ASSERT_FALSE(ds18b20_stub_remove(0x02));
    TEST_ASSERT_FALSE(ds18b20_stub_remove(0x04));
    TEST_ASSERT_TRUE(ds18b20_stub_add(0x02));
    TEST_ASSERT_EQUAL_UINT8(0x02, ds18b20_stub_sensor(2)->number);
}

TEST_CASE("ds18b20_stub: set updates temperature and presence",
          "[ds18b20_stub]")
{
    ds18b20_stub_reset();
    TEST_ASSERT_TRUE(ds18b20_stub_add(0x23));

    TEST_ASSERT_TRUE(
        ds18b20_stub_set(0x23, 2150, Ds18b20TemperaturePresence::kKnown));
    const auto* sensor = ds18b20_stub_sensor(0);
    TEST_ASSERT_EQUAL_INT16(2150, sensor->temperature_centi);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(Ds18b20TemperaturePresence::kKnown),
                          static_cast<int>(sensor->temperature_presence));

    TEST_ASSERT_TRUE(
        ds18b20_stub_set(0x23, -525, Ds18b20TemperaturePresence::kUnknown));
    sensor = ds18b20_stub_sensor(0);
    TEST_ASSERT_EQUAL_INT16(-525, sensor->temperature_centi);
    TEST_ASSERT_EQUAL_INT(
        static_cast<int>(Ds18b20TemperaturePresence::kUnknown),
        static_cast<int>(sensor->temperature_presence));

    TEST_ASSERT_FALSE(
        ds18b20_stub_set(0x24, 1000, Ds18b20TemperaturePresence::kKnown));
}

TEST_CASE("ds18b20_stub: device ID is family 28 with serial byte and CRC",
          "[ds18b20_stub]")
{
    const std::array<std::uint8_t, 8> expected_23{0x28, 0x00, 0x00, 0x00,
                                                  0x00, 0x00, 0x23, 0xDF};
    const std::array<std::uint8_t, 8> expected_03{0x28, 0x00, 0x00, 0x00,
                                                  0x00, 0x00, 0x03, 0xFC};

    const auto id_23 = ds18b20_stub_device_id(0x23);
    const auto id_03 = ds18b20_stub_device_id(0x03);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_23.data(), id_23.data(), 8);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expected_03.data(), id_03.data(), 8);
    TEST_ASSERT_TRUE(id_23 == ds18b20_stub_device_id(0x23));
    TEST_ASSERT_FALSE(id_23 == id_03);
}
