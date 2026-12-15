// Sensor-name mapping updates (§5.1.3).
#include "logic/sensor_configuration.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <algorithm>
#include <utility>

#include <cassert>
#include <cstddef>
#include <string_view>

namespace thermo::logic {
namespace {

bool is_mapped(espidfcpp::OnewireDeviceId const& device_id,
               SensorNameMappings const& mappings) noexcept
{
    return std::ranges::any_of(mappings,
                               [&device_id](SensorNameMapping const& entry) {
                                   return entry.device_id_ == device_id;
                               });
}

bool is_detected(espidfcpp::OnewireDeviceId const& device_id,
                 espidfcpp::Ds18b20Readings const& readings) noexcept
{
    return std::ranges::any_of(readings, [&device_id](const auto& reading) {
        return reading.device_id_ == device_id;
    });
}

SensorNameMapping new_mapping(
    espidfcpp::OnewireDeviceId const& device_id) noexcept
{
    return SensorNameMapping{
        device_id, normalize_sensor_name(device_id, std::string_view{})};
}

void assert_preconditions(SensorNameMappings const& mappings,
                          espidfcpp::Ds18b20Readings const& readings) noexcept
{
    assert(readings.size() <= mappings.capacity());

    for (std::size_t index = 0; index < readings.size(); ++index) {
        for (std::size_t other = index + 1; other < readings.size(); ++other) {
            assert(readings[index].device_id_ != readings[other].device_id_);
        }
    }

    for (const SensorNameMapping& mapping : mappings) {
        assert(!mapping.sensor_name_.empty());
    }
}

}  // namespace

ConfigurationChanged update_sensor_configuration(
    SensorNameMappings& mappings,
    espidfcpp::Ds18b20Readings const& readings) noexcept
{
    assert_preconditions(mappings, readings);

    ConfigurationChanged changed = ConfigurationChanged::kUnchanged;

    // Prefer empty capacity over evicting a mapping the user may have named.
    for (const auto& reading : readings) {
        if (is_mapped(reading.device_id_, mappings)) {
            continue;
        }
        if (mappings.full()) {
            break;
        }
        mappings.push_back(new_mapping(reading.device_id_));
        changed = ConfigurationChanged::kChanged;
    }

    // Every reading still missing now has a stale mapping to take: the readings
    // and mappings share a capacity, so there are at least as many stale
    // entries as remaining readings.
    for (const auto& reading : readings) {
        if (is_mapped(reading.device_id_, mappings)) {
            continue;
        }
        const auto stale = std::ranges::find_if(
            mappings, [&readings](SensorNameMapping const& mapping) {
                return !is_detected(mapping.device_id_, readings);
            });
        assert(stale != mappings.end());
        if (stale == mappings.end()) {
            std::unreachable();
        }
        *stale = new_mapping(reading.device_id_);
        changed = ConfigurationChanged::kChanged;
    }

    return changed;
}

SensorDetection sensor_detection(
    espidfcpp::OnewireDeviceId const& device_id,
    espidfcpp::Ds18b20Readings const& readings) noexcept
{
    const auto found =
        std::ranges::find_if(readings, [&device_id](const auto& reading) {
            return reading.device_id_ == device_id;
        });
    if (found == readings.end()) {
        return SensorDetection::kNotDetected;
    }
    return found->temperature_.has_value()
               ? SensorDetection::kDetected
               : SensorDetection::kDetectedUnreadable;
}

std::size_t empty_sensor_slots(SensorNameMappings const& mappings) noexcept
{
    return mappings.capacity() - mappings.size();
}

}  // namespace thermo::logic
