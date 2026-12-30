// Tests for building the Run-mode sensor sample from one bus scan and stored
// mappings (`thermo::logic::build_sensors_sample`).
//
// Coverage:
//
//   * a failed scan yields the chip temperature and no sensor readings;
//   * mapped readable sensors keep mapping order and temperatures;
//   * mapped but absent or unreadable sensors carry `kTempNull` in place;
//   * unmapped sensors append in discovery order with ROM-ID names, including
//     unreadable ones with `kTempNull`;
//   * mapping names resolve through `effective_sensor_name()`;
//   * the sample time and chip temperature are preserved.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string_view>

#include "espidfcpp/ds18b20.hpp"
#include "logic/configuration_data.hpp"
#include "logic/payload.hpp"
#include "logic/sensor_sample.hpp"
#include "logic/temp_format.hpp"
#include "unity.h"

namespace {

using thermo::espidfcpp::Ds18b20Error;
using thermo::espidfcpp::Ds18b20Readings;
using thermo::espidfcpp::format_device_id;
using thermo::espidfcpp::OnewireDeviceId;
using thermo::espidfcpp::TemperatureReadError;
using thermo::espidfcpp::TemperatureSensorReading;
using thermo::logic::build_sensors_sample;
using thermo::logic::kTempNull;
using thermo::logic::SensorName;
using thermo::logic::SensorNameMapping;
using thermo::logic::SensorNameMappings;
using thermo::logic::SensorReading;
using thermo::logic::SensorsSample;
using thermo::utility::CentiCelsius;

using Scan = std::expected<Ds18b20Readings, Ds18b20Error>;

constexpr std::int64_t kEpoch = 1765065600;

OnewireDeviceId make_id(std::uint8_t seed) noexcept
{
    OnewireDeviceId id{};
    for (std::size_t index = 0; index < id.size(); ++index) {
        id[index] = static_cast<std::byte>(static_cast<unsigned>(seed) + index);
    }
    return id;
}

SensorName default_name(std::uint8_t seed) noexcept
{
    return SensorName{format_device_id(make_id(seed))};
}

SensorNameMapping make_mapping(std::uint8_t seed,
                               std::string_view name) noexcept
{
    return SensorNameMapping{make_id(seed), SensorName{name}};
}

void add_mapping(SensorNameMappings& mappings, std::uint8_t seed,
                 std::string_view name)
{
    mappings.push_back(make_mapping(seed, name));
}

TemperatureSensorReading make_reading(std::uint8_t seed,
                                      std::int16_t temp) noexcept
{
    TemperatureSensorReading reading{};
    reading.device_id_ = make_id(seed);
    reading.temperature_ = CentiCelsius{temp};
    return reading;
}

TemperatureSensorReading make_unreadable_reading(std::uint8_t seed) noexcept
{
    TemperatureSensorReading reading{};
    reading.device_id_ = make_id(seed);
    reading.temperature_ =
        std::unexpected(TemperatureReadError::kScratchpadBadCrc);
    return reading;
}

void add_reading(Ds18b20Readings& readings, std::uint8_t seed,
                 std::int16_t temp)
{
    readings.push_back(make_reading(seed, temp));
}

void add_unreadable_reading(Ds18b20Readings& readings, std::uint8_t seed)
{
    readings.push_back(make_unreadable_reading(seed));
}

SensorsSample build(SensorNameMappings const& mappings,
                    Ds18b20Readings const& readings)
{
    return build_sensors_sample(
        std::chrono::sys_seconds{std::chrono::seconds{kEpoch}},
        CentiCelsius{2350}, mappings, Scan{readings});
}

void assert_reading(SensorsSample const& sample, std::size_t index,
                    std::string_view name, std::int16_t temp)
{
    TEST_ASSERT_TRUE(index < sample.temperature_sensors_.size());
    const SensorReading& reading = sample.temperature_sensors_[index];
    TEST_ASSERT_EQUAL_STRING(name.data(), reading.name_.c_str());
    TEST_ASSERT_EQUAL_INT16(temp, reading.temperature_.raw());
}

}  // namespace

TEST_CASE("sensor sample: a failed scan yields chip-only data",
          "[sensor_sample]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 1, "Outside");

    const Scan scan{std::unexpect, Ds18b20Error::kBusStuckLow};
    const SensorsSample sample = build_sensors_sample(
        std::chrono::sys_seconds{std::chrono::seconds{kEpoch}},
        CentiCelsius{2350}, mappings, scan);

    TEST_ASSERT_EQUAL_INT64(kEpoch,
                            sample.sample_time_.time_since_epoch().count());
    TEST_ASSERT_EQUAL_INT16(2350, sample.chip_temperature_.raw());
    TEST_ASSERT_TRUE(sample.temperature_sensors_.empty());
}

TEST_CASE("sensor sample: mapped sensors keep mapping order", "[sensor_sample]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 1, "Outside");
    add_mapping(mappings, 2, "Garage");

    Ds18b20Readings readings;
    add_reading(readings, 2, 2400);
    add_reading(readings, 1, 1200);

    const SensorsSample sample = build(mappings, readings);

    TEST_ASSERT_EQUAL_UINT(2, sample.temperature_sensors_.size());
    assert_reading(sample, 0, "Outside", 1200);
    assert_reading(sample, 1, "Garage", 2400);
    TEST_ASSERT_EQUAL_INT64(kEpoch,
                            sample.sample_time_.time_since_epoch().count());
    TEST_ASSERT_EQUAL_INT16(2350, sample.chip_temperature_.raw());
}

TEST_CASE("sensor sample: absent mapped sensors appear as kTempNull",
          "[sensor_sample]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 1, "Outside");
    add_mapping(mappings, 2, "Garage");

    Ds18b20Readings readings;
    add_reading(readings, 1, 1200);

    const SensorsSample sample = build(mappings, readings);

    TEST_ASSERT_EQUAL_UINT(2, sample.temperature_sensors_.size());
    assert_reading(sample, 0, "Outside", 1200);
    assert_reading(sample, 1, "Garage", kTempNull);
}

TEST_CASE("sensor sample: unreadable mapped sensors appear as kTempNull",
          "[sensor_sample]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 1, "Outside");

    Ds18b20Readings readings;
    add_unreadable_reading(readings, 1);

    const SensorsSample sample = build(mappings, readings);

    TEST_ASSERT_EQUAL_UINT(1, sample.temperature_sensors_.size());
    assert_reading(sample, 0, "Outside", kTempNull);
}

TEST_CASE("sensor sample: unmapped sensors append after mapped sensors",
          "[sensor_sample]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 1, "Outside");

    Ds18b20Readings readings;
    add_reading(readings, 3, 3000);
    add_reading(readings, 1, 1200);
    add_reading(readings, 2, 2000);

    const SensorsSample sample = build(mappings, readings);

    const SensorName second = default_name(2);
    const SensorName third = default_name(3);
    TEST_ASSERT_EQUAL_UINT(3, sample.temperature_sensors_.size());
    assert_reading(sample, 0, "Outside", 1200);
    assert_reading(sample, 1, third.c_str(), 3000);
    assert_reading(sample, 2, second.c_str(), 2000);
}

TEST_CASE("sensor sample: unreadable unmapped sensors carry kTempNull",
          "[sensor_sample]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 1, "Outside");

    Ds18b20Readings readings;
    add_reading(readings, 1, 1200);
    add_unreadable_reading(readings, 2);

    const SensorsSample sample = build(mappings, readings);

    const SensorName fallback = default_name(2);
    TEST_ASSERT_EQUAL_UINT(2, sample.temperature_sensors_.size());
    assert_reading(sample, 0, "Outside", 1200);
    assert_reading(sample, 1, fallback.c_str(), kTempNull);
}

TEST_CASE("sensor sample: mapping names resolve through the effective name",
          "[sensor_sample]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 1, "  ");
    add_mapping(mappings, 2, " Garage ");

    Ds18b20Readings readings;
    add_reading(readings, 1, 1200);
    add_reading(readings, 2, 2400);

    const SensorsSample sample = build(mappings, readings);

    const SensorName rom_id = default_name(1);
    TEST_ASSERT_EQUAL_UINT(2, sample.temperature_sensors_.size());
    assert_reading(sample, 0, rom_id.c_str(), 1200);
    assert_reading(sample, 1, "Garage", 2400);
}
