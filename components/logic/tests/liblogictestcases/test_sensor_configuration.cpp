// Tests for bringing the sensor-name mappings up to date with the devices
// discovered on the 1-Wire bus (`thermo::logic::update_sensor_configuration`).
//
// The function is pure policy: it inspects device IDs only, never temperatures,
// hardware, or NVS. The cases therefore need no board.
//
// Coverage:
//
//   * an empty reading set leaves the mappings untouched, including size,
//     order, and names;
//   * devices present in both containers keep their position and name;
//   * while capacity remains, new devices are appended in readings order;
//   * a full mapping replaces its first stale entry (one whose device is not in
//     the readings), so spare capacity is used before anything is overwritten;
//   * repeated replacements walk the stale entries from the front;
//   * new mappings default to the uppercase ROM-ID text, which is never empty;
//   * temperatures are irrelevant.
//
// Two inputs are preconditions rather than supported data: a duplicate device
// ID in `readings`, and an existing mapping with an empty sensor name. The
// function asserts on both. A Unity case cannot observe that abort without a
// separate fork/exec harness, so neither is exercised here.
//
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>

#include "espidfcpp/ds18b20.hpp"
#include "logic/configuration_data.hpp"
#include "logic/sensor_configuration.hpp"
#include "unity.h"

namespace {

using thermo::espidfcpp::Ds18b20Readings;
using thermo::espidfcpp::format_device_id;
using thermo::espidfcpp::OnewireDeviceId;
using thermo::espidfcpp::TemperatureSensorReading;
using thermo::logic::ConfigurationChanged;
using thermo::logic::empty_sensor_slots;
using thermo::logic::sensor_detection;
using thermo::logic::SensorDetection;
using thermo::logic::SensorName;
using thermo::logic::SensorNameMapping;
using thermo::logic::SensorNameMappings;
using thermo::logic::update_sensor_configuration;
using thermo::utility::CentiCelsius;

// Distinct device IDs from a one-byte seed. The seed is small, so the resulting
// bytes stay far apart between cases.
OnewireDeviceId make_id(std::uint8_t seed) noexcept
{
    OnewireDeviceId id{};
    for (std::size_t index = 0; index < id.size(); ++index) {
        id[index] = static_cast<std::byte>(static_cast<unsigned>(seed) + index);
    }
    return id;
}

// A discovered device with an unreadable temperature. The update must not care:
// an empty optional is still a discovered device.
TemperatureSensorReading make_reading(std::uint8_t seed) noexcept
{
    TemperatureSensorReading reading{};
    reading.device_id_ = make_id(seed);
    return reading;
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

void add_reading(Ds18b20Readings& readings, std::uint8_t seed)
{
    readings.push_back(make_reading(seed));
}

// The name a newly discovered device receives: the uppercase 16-hex ROM ID.
SensorName default_name(std::uint8_t seed) noexcept
{
    return SensorName{format_device_id(make_id(seed))};
}

void assert_entry(SensorNameMappings const& mappings, std::size_t index,
                  std::uint8_t seed, std::string_view name)
{
    TEST_ASSERT_TRUE(index < mappings.size());
    const OnewireDeviceId expected = make_id(seed);
    TEST_ASSERT_EQUAL_MEMORY(expected.data(), mappings[index].device_id_.data(),
                             expected.size());
    TEST_ASSERT_EQUAL_STRING(name.data(), mappings[index].sensor_name_.c_str());
}

void assert_default_entry(SensorNameMappings const& mappings, std::size_t index,
                          std::uint8_t seed)
{
    const SensorName expected = default_name(seed);
    TEST_ASSERT_FALSE(expected.empty());
    assert_entry(mappings, index, seed, expected.c_str());
}

// Run the update and assert it reported no change, so a caller that persists
// only on change does not rewrite the configuration on every boot.
void expect_unchanged(SensorNameMappings& mappings,
                      Ds18b20Readings const& readings)
{
    TEST_ASSERT_EQUAL(ConfigurationChanged::kUnchanged,
                      update_sensor_configuration(mappings, readings));
}

// Run the update and assert it reported a change, so the caller knows to
// persist the updated mappings.
void expect_changed(SensorNameMappings& mappings,
                    Ds18b20Readings const& readings)
{
    TEST_ASSERT_EQUAL(ConfigurationChanged::kChanged,
                      update_sensor_configuration(mappings, readings));
}

}  // namespace

// --- Empty input -------------------------------------------------------------

TEST_CASE("sensor configuration: empty readings leave mappings unchanged",
          "[sensor_configuration]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 1, "Outside");
    add_mapping(mappings, 2, "Garage");

    const SensorNameMappings before = mappings;
    const Ds18b20Readings readings;

    expect_unchanged(mappings, readings);

    TEST_ASSERT_EQUAL_UINT(before.size(), mappings.size());
    for (std::size_t index = 0; index < before.size(); ++index) {
        TEST_ASSERT_EQUAL_MEMORY(before[index].device_id_.data(),
                                 mappings[index].device_id_.data(),
                                 before[index].device_id_.size());
        TEST_ASSERT_EQUAL_STRING(before[index].sensor_name_.c_str(),
                                 mappings[index].sensor_name_.c_str());
    }
}

TEST_CASE("sensor configuration: empty readings and empty mappings stay empty",
          "[sensor_configuration]")
{
    SensorNameMappings mappings;
    const Ds18b20Readings readings;

    expect_unchanged(mappings, readings);

    TEST_ASSERT_TRUE(mappings.empty());
}

// --- Existing devices are preserved -----------------------------------------

TEST_CASE("sensor configuration: mapped devices keep their name and position",
          "[sensor_configuration]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 1, "Outside");
    add_mapping(mappings, 2, "Garage");

    Ds18b20Readings readings;
    add_reading(readings, 2);
    add_reading(readings, 1);

    expect_unchanged(mappings, readings);

    // The readings order must not reorder the existing mappings.
    TEST_ASSERT_EQUAL_UINT(2, mappings.size());
    assert_entry(mappings, 0, 1, "Outside");
    assert_entry(mappings, 1, 2, "Garage");
}

TEST_CASE("sensor configuration: an existing friendly name is kept verbatim",
          "[sensor_configuration]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 1, "Outside sensor");

    Ds18b20Readings readings;
    add_reading(readings, 1);

    expect_unchanged(mappings, readings);

    TEST_ASSERT_EQUAL_UINT(1, mappings.size());
    assert_entry(mappings, 0, 1, "Outside sensor");
}

// --- Appending while capacity remains ---------------------------------------

TEST_CASE("sensor configuration: a new device is appended when space remains",
          "[sensor_configuration]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 1, "Outside");

    Ds18b20Readings readings;
    add_reading(readings, 1);
    add_reading(readings, 2);

    expect_changed(mappings, readings);

    TEST_ASSERT_EQUAL_UINT(2, mappings.size());
    assert_entry(mappings, 0, 1, "Outside");
    assert_default_entry(mappings, 1, 2);
}

TEST_CASE(
    "sensor configuration: new devices fill the mappings in reading order",
    "[sensor_configuration]")
{
    SensorNameMappings mappings;

    // Any reading order is possible: the Dallas search order is not stable.
    Ds18b20Readings readings;
    add_reading(readings, 3);
    add_reading(readings, 1);
    add_reading(readings, 2);

    expect_changed(mappings, readings);

    TEST_ASSERT_EQUAL_UINT(3, mappings.size());
    assert_default_entry(mappings, 0, 3);
    assert_default_entry(mappings, 1, 1);
    assert_default_entry(mappings, 2, 2);
}

TEST_CASE("sensor configuration: spare capacity is used before a stale entry",
          "[sensor_configuration]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 9, "Old spare");
    add_mapping(mappings, 1, "Outside");

    // Device 2 is new, but the vector is not full, so the stale spare must be
    // kept and the new device appended.
    Ds18b20Readings readings;
    add_reading(readings, 1);
    add_reading(readings, 2);

    expect_changed(mappings, readings);

    TEST_ASSERT_EQUAL_UINT(3, mappings.size());
    assert_entry(mappings, 0, 9, "Old spare");
    assert_entry(mappings, 1, 1, "Outside");
    assert_default_entry(mappings, 2, 2);
}

// --- Replacing stale entries when full --------------------------------------

TEST_CASE("sensor configuration: a full mapping replaces its first stale entry",
          "[sensor_configuration]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 9, "Old one");
    add_mapping(mappings, 1, "Outside");
    add_mapping(mappings, 8, "Old two");

    Ds18b20Readings readings;
    add_reading(readings, 1);
    add_reading(readings, 2);

    expect_changed(mappings, readings);

    // Device 9 is the first stale entry, so device 2 takes its slot. The
    // existing device and the later stale entry are untouched.
    TEST_ASSERT_EQUAL_UINT(3, mappings.size());
    assert_default_entry(mappings, 0, 2);
    assert_entry(mappings, 1, 1, "Outside");
    assert_entry(mappings, 2, 8, "Old two");
}

TEST_CASE("sensor configuration: repeated replacements walk stale entries",
          "[sensor_configuration]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 9, "Old one");
    add_mapping(mappings, 1, "Outside");
    add_mapping(mappings, 8, "Old two");

    Ds18b20Readings readings;
    add_reading(readings, 1);
    add_reading(readings, 2);
    add_reading(readings, 3);

    expect_changed(mappings, readings);

    // Device 2 replaces the first stale entry (index 0), then device 3 replaces
    // the first stale entry remaining (index 2).
    TEST_ASSERT_EQUAL_UINT(3, mappings.size());
    assert_default_entry(mappings, 0, 2);
    assert_entry(mappings, 1, 1, "Outside");
    assert_default_entry(mappings, 2, 3);
}

TEST_CASE("sensor configuration: all stale entries can be replaced",
          "[sensor_configuration]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 9, "Old one");
    add_mapping(mappings, 8, "Old two");
    add_mapping(mappings, 7, "Old three");

    Ds18b20Readings readings;
    add_reading(readings, 1);
    add_reading(readings, 2);
    add_reading(readings, 3);

    expect_changed(mappings, readings);

    // The whole vector is stale, so the readings take every slot in order.
    TEST_ASSERT_EQUAL_UINT(3, mappings.size());
    assert_default_entry(mappings, 0, 1);
    assert_default_entry(mappings, 1, 2);
    assert_default_entry(mappings, 2, 3);
}

// --- Temperatures are irrelevant --------------------------------------------

TEST_CASE("sensor configuration: mappings do not depend on temperatures",
          "[sensor_configuration]")
{
    SensorNameMappings mappings;
    add_mapping(mappings, 1, "Outside");

    Ds18b20Readings readings;
    add_reading(readings, 1);
    readings[0].temperature_ = CentiCelsius{2150};
    add_reading(readings, 2);
    TEST_ASSERT_FALSE(readings[1].temperature_.has_value());

    expect_changed(mappings, readings);

    TEST_ASSERT_EQUAL_UINT(2, mappings.size());
    assert_entry(mappings, 0, 1, "Outside");
    assert_default_entry(mappings, 1, 2);
}

// --- Detection classification ------------------------------------------------

TEST_CASE("sensor detection: a readable reading is detected",
          "[sensor_configuration]")
{
    Ds18b20Readings readings;
    add_reading(readings, 1);
    readings[0].temperature_ = CentiCelsius{2150};

    TEST_ASSERT_EQUAL(SensorDetection::kDetected,
                      sensor_detection(make_id(1), readings));
}

TEST_CASE("sensor detection: an unreadable reading is detected-unreadable",
          "[sensor_configuration]")
{
    Ds18b20Readings readings;
    add_reading(readings, 1);
    TEST_ASSERT_FALSE(readings[0].temperature_.has_value());

    TEST_ASSERT_EQUAL(SensorDetection::kDetectedUnreadable,
                      sensor_detection(make_id(1), readings));
}

TEST_CASE("sensor detection: an absent device is not detected",
          "[sensor_configuration]")
{
    Ds18b20Readings readings;
    add_reading(readings, 2);

    TEST_ASSERT_EQUAL(SensorDetection::kNotDetected,
                      sensor_detection(make_id(1), readings));
}

TEST_CASE("sensor detection: empty readings detect nothing",
          "[sensor_configuration]")
{
    const Ds18b20Readings readings;

    TEST_ASSERT_EQUAL(SensorDetection::kNotDetected,
                      sensor_detection(make_id(1), readings));
}

TEST_CASE("sensor detection: empty slots count capacity never used",
          "[sensor_configuration]")
{
    SensorNameMappings mappings;

    TEST_ASSERT_EQUAL_UINT(mappings.capacity(), empty_sensor_slots(mappings));

    add_mapping(mappings, 1, "Outside");
    TEST_ASSERT_EQUAL_UINT(mappings.capacity() - 1,
                           empty_sensor_slots(mappings));

    add_mapping(mappings, 2, "Garage");
    add_mapping(mappings, 3, "Cellar");
    TEST_ASSERT_EQUAL_UINT(0, empty_sensor_slots(mappings));
}

// --- Contract ----------------------------------------------------------------

TEST_CASE("sensor configuration: accepts const readings and is noexcept",
          "[sensor_configuration]")
{
    static_assert(
        std::is_nothrow_invocable_v<decltype(&update_sensor_configuration),
                                    SensorNameMappings&,
                                    Ds18b20Readings const&>,
        "the update must not throw or require mutable readings");
    static_assert(
        std::is_invocable_v<decltype(&update_sensor_configuration),
                            SensorNameMappings&, Ds18b20Readings const&>);
    static_assert(
        std::is_same_v<
            std::invoke_result_t<decltype(&update_sensor_configuration),
                                 SensorNameMappings&, Ds18b20Readings const&>,
            ConfigurationChanged>,
        "the update reports whether the caller must persist the mappings");
    TEST_PASS();
}
