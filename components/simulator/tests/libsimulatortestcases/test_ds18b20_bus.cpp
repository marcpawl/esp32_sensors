// Host tests for the hal_stub virtual DS18B20 bus, driven through the
// unchanged DS18B20 wrapper.
//
// `hal_stub` models the DS18B20 1-Wire traffic on the open-drain GPIO pin and
// redirects the wrapper's microsecond delays into virtual time. These cases
// read through `logic::Board::sensors()` so the real bit-banged driver,
// Dallas search, scratchpad CRC, and temperature decoding all run as they do
// in `donny`.
#include "unity.h"
#include "unity_test_runner.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "espidfcpp/ds18b20.hpp"
#include "hal_stub/ds18b20_stub.hpp"
#include "logic/board.hpp"

namespace {

using thermo::espidfcpp::Ds18b20Readings;
using thermo::espidfcpp::OnewireDeviceId;
using thermo::espidfcpp::TemperatureReadError;
using thermo::hal::stub::ds18b20_stub_add;
using thermo::hal::stub::ds18b20_stub_device_id;
using thermo::hal::stub::ds18b20_stub_reset;
using thermo::hal::stub::ds18b20_stub_set;

OnewireDeviceId expected_id(std::uint8_t number)
{
    const auto bytes = ds18b20_stub_device_id(number);
    OnewireDeviceId id{};
    for (std::size_t i = 0; i < id.size(); ++i) {
        id[i] = static_cast<std::byte>(bytes[i]);
    }
    return id;
}

}  // namespace

TEST_CASE("ds18b20 stub bus: no sensors discovers nothing", "[ds18b20_bus]")
{
    ds18b20_stub_reset();
    thermo::logic::Board board;
    const auto result = board.sensors().read();
    TEST_ASSERT_TRUE(result.has_value());
    if (!result.has_value()) {
        return;
    }
    TEST_ASSERT_TRUE(result->empty());
}

TEST_CASE("ds18b20 stub bus: discovers sensors and decodes temperatures",
          "[ds18b20_bus]")
{
    ds18b20_stub_reset();
    TEST_ASSERT_TRUE(ds18b20_stub_add(0x23));
    TEST_ASSERT_TRUE(ds18b20_stub_add(0x03));
    TEST_ASSERT_TRUE(ds18b20_stub_set(0x23, 2150));
    // Present but unreadable: the device is discovered, yet its scratchpad
    // CRC is bad so the wrapper reports the CRC error after retrying.
    TEST_ASSERT_TRUE(ds18b20_stub_set(0x03, std::nullopt));

    thermo::logic::Board board;
    const auto result = board.sensors().read();
    TEST_ASSERT_TRUE(result.has_value());
    if (!result.has_value()) {
        ds18b20_stub_reset();
        return;
    }
    const Ds18b20Readings& readings = *result;
    TEST_ASSERT_EQUAL_UINT32(2, readings.size());
    TEST_ASSERT_TRUE(expected_id(0x03) == readings[0].device_id_);
    TEST_ASSERT_TRUE(expected_id(0x23) == readings[1].device_id_);
    const auto& unreadable = readings[0].temperature_;
    TEST_ASSERT_FALSE(unreadable.has_value());
    if (!unreadable.has_value()) {
        TEST_ASSERT_EQUAL_INT(
            static_cast<int>(TemperatureReadError::kScratchpadBadCrc),
            static_cast<int>(unreadable.error()));
    }
    TEST_ASSERT_TRUE(readings[1].temperature_.has_value());
    TEST_ASSERT_EQUAL_INT(
        2150, readings[1]
                  .temperature_.value_or(thermo::utility::CentiCelsius{0})
                  .raw());
    ds18b20_stub_reset();
}
