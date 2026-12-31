// Build the Run-mode sensor sample from one bus scan and stored mappings.
#include "logic/sensor_sample.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <algorithm>
#include <chrono>
#include <expected>
#include <ranges>
#include <string_view>

#include "logic/temp_format.hpp"

namespace thermo::logic {
namespace {

utility::CentiCelsius reading_temperature(
    espidfcpp::TemperatureSensorReading const& reading) noexcept
{
    if (reading.temperature_.has_value()) {
        return *reading.temperature_;
    }
    return utility::CentiCelsius{kTempNull};
}

bool is_mapped(espidfcpp::OnewireDeviceId const& device_id,
               SensorNameMappings const& mappings) noexcept
{
    return std::ranges::any_of(mappings,
                               [&device_id](SensorNameMapping const& mapping) {
                                   return mapping.device_id_ == device_id;
                               });
}

}  // namespace

SensorsSample build_sensors_sample(
    std::chrono::sys_seconds sample_time,
    utility::CentiCelsius chip_temperature, SensorNameMappings const& mappings,
    std::expected<espidfcpp::Ds18b20Readings, espidfcpp::Ds18b20Error> const&
        scan) noexcept
{
    SensorsSample sample;
    sample.sample_time_ = sample_time;
    sample.chip_temperature_ = chip_temperature;
    if (!scan.has_value()) {
        return sample;
    }

    auto const& readings = *scan;
    for (SensorNameMapping const& mapping : mappings) {
        const auto found = std::ranges::find_if(
            readings,
            [&mapping](espidfcpp::TemperatureSensorReading const& reading) {
                return reading.device_id_ == mapping.device_id_;
            });
        utility::CentiCelsius temperature{kTempNull};
        if (found != readings.end()) {
            temperature = reading_temperature(*found);
        }
        sample.temperature_sensors_.push_back(
            SensorReading{effective_sensor_name(mapping), temperature});
    }

    for (espidfcpp::TemperatureSensorReading const& reading : readings) {
        if (is_mapped(reading.device_id_, mappings)) {
            continue;
        }
        if (sample.temperature_sensors_.full()) {
            break;
        }
        sample.temperature_sensors_.push_back(SensorReading{
            normalize_sensor_name(reading.device_id_, std::string_view{}),
            reading_temperature(reading)});
    }

    return sample;
}

}  // namespace thermo::logic
