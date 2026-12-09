// Tests for the spreadsheet upload body (`logic::build_json`).
//
// The receiver accepts exactly one `{"samples":[…]}` object, so the structure
// (key names, ordering, the chip-first pair, omission of missing readings) and
// the escaping of untrusted sensor names are asserted precisely.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <string>

#include <cstdint>
#include <cstring>

#include "logic/limits.hpp"
#include "logic/payload.hpp"
#include "logic/temp_format.hpp"
#include "unity.h"

namespace {

using thermo::logic::build_json;
using thermo::logic::kTempNull;
using thermo::logic::SensorName;
using thermo::logic::SensorReading;
using thermo::logic::SensorsSample;
using thermo::utility::CentiCelsius;

constexpr std::int64_t kEpoch = 1765065600;

SensorsSample make_sample(std::int16_t chip)
{
    SensorsSample sample{};
    sample.sample_time_ =
        std::chrono::sys_seconds{std::chrono::seconds{kEpoch}};
    sample.chip_temperature_ = CentiCelsius{chip};
    return sample;
}

void add_reading(SensorsSample& sample, const char* name, std::int16_t temp)
{
    sample.temperature_sensors_.push_back(
        SensorReading{SensorName{name}, CentiCelsius{temp}});
}

}  // namespace

TEST_CASE("build_json: chip plus two named sensors", "[build_json]")
{
    SensorsSample sample = make_sample(2350);
    add_reading(sample, "outside", 1240);
    add_reading(sample, "greenhouse", 2410);

    const auto json = build_json(sample);

    TEST_ASSERT_EQUAL_STRING(
        "{\"samples\":[{\"timestamp\":1765065600,\"sensors\":["
        "{\"name\":\"chip\",\"value\":23.5},"
        "{\"name\":\"outside\",\"value\":12.4},"
        "{\"name\":\"greenhouse\",\"value\":24.1}]}]}",
        json.c_str());
}

TEST_CASE("build_json: chip only has a single pair", "[build_json]")
{
    SensorsSample sample = make_sample(2350);

    const auto json = build_json(sample);

    TEST_ASSERT_EQUAL_STRING(
        "{\"samples\":[{\"timestamp\":1765065600,\"sensors\":["
        "{\"name\":\"chip\",\"value\":23.5}]}]}",
        json.c_str());
}

TEST_CASE("build_json: missing readings are omitted, not null", "[build_json]")
{
    SensorsSample sample = make_sample(kTempNull);
    add_reading(sample, "outside", 1240);
    add_reading(sample, "dead", kTempNull);

    const auto json = build_json(sample);

    TEST_ASSERT_EQUAL_STRING(
        "{\"samples\":[{\"timestamp\":1765065600,\"sensors\":["
        "{\"name\":\"outside\",\"value\":12.4}]}]}",
        json.c_str());
}

TEST_CASE("build_json: an empty sensor name becomes sensorN", "[build_json]")
{
    SensorsSample sample = make_sample(kTempNull);
    add_reading(sample, "", 1000);
    add_reading(sample, "", 2000);

    const auto json = build_json(sample);

    TEST_ASSERT_EQUAL_STRING(
        "{\"samples\":[{\"timestamp\":1765065600,\"sensors\":["
        "{\"name\":\"sensor1\",\"value\":10.0},"
        "{\"name\":\"sensor2\",\"value\":20.0}]}]}",
        json.c_str());
}

TEST_CASE("build_json: sensor names are JSON-escaped", "[build_json]")
{
    std::string name = "q\"b\\c\n";
    name.push_back('\x01');
    name += "x";

    SensorsSample sample = make_sample(2350);
    add_reading(sample, name.c_str(), 1240);

    const auto json = build_json(sample);

    TEST_ASSERT_EQUAL_STRING(
        "{\"samples\":[{\"timestamp\":1765065600,\"sensors\":["
        "{\"name\":\"chip\",\"value\":23.5},"
        "{\"name\":\"q\\\"b\\\\c\\n\\u0001x\",\"value\":12.4}]}]}",
        json.c_str());
}

TEST_CASE("build_json: a name at the length limit fits the payload",
          "[build_json]")
{
    std::string name(thermo::logic::limits::kMaxSensorNameLength, 'n');

    SensorsSample sample = make_sample(2350);
    add_reading(sample, name.c_str(), 1240);

    const auto json = build_json(sample);

    TEST_ASSERT_TRUE(json.size() <= thermo::logic::limits::kMaxPayloadBytes);
    TEST_ASSERT_NOT_NULL(strstr(json.c_str(), name.c_str()));
}
