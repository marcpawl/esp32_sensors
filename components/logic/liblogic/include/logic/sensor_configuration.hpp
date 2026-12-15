// Bring the persisted sensor-name mappings up to date with the devices seen on
// the 1-Wire bus (§5.1.3).
//
// This is pure policy: it inspects only device IDs, never temperatures,
// hardware, or NVS, so it is testable without a board.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>
#include <cstdint>

#include "espidfcpp/ds18b20.hpp"
#include "logic/configuration_data.hpp"

namespace thermo::logic {

enum class ConfigurationChanged : std::uint8_t { kUnchanged = 0, kChanged };

// Ensure every device in `readings` has a mapping in `mappings`.
//
// The rules, applied in this order:
//   * a device present in both containers is left untouched: its position and
//     friendly name are preserved;
//   * while `mappings` has spare capacity, each newly detected device is
//     appended in `readings` order;
//   * if detected devices still remain and `mappings` is full, the first entry
//     whose device is not in `readings` is replaced in place, again in
//     `readings` order.
//
// A new mapping's name is the device's uppercase ROM-ID text, the same
// non-empty default `normalize_sensor_name` gives a blank name.
//
// Postcondition: every device in `readings` is in `mappings`. `mappings` may
// still contain stale entries, and an empty `readings` leaves it unchanged.
//
// Returns `ConfigurationChanged::kChanged` when any mapping was added or
// replaced, and `ConfigurationChanged::kUnchanged` otherwise, so the caller can
// decide whether the configuration must be persisted.
//
// Preconditions (violations abort through `assert`):
//   * `readings` contains no duplicate device IDs;
//   * every existing mapping has a non-empty sensor name;
//   * `readings.size() <= mappings.capacity()`, guaranteed by the shared
//     capacity type but checked here because the two containers are separate.
ConfigurationChanged update_sensor_configuration(
    SensorNameMappings& mappings,
    espidfcpp::Ds18b20Readings const& readings) noexcept;

// Whether one device is in a bus scan, for the Configure page's
// per-sensor status. A device discovered with an unreadable
// scratchpad is present but gives no temperature, so it is distinct
// from both a readable detection and an absent device.
enum class SensorDetection : std::uint8_t {
    kNotDetected = 0,
    kDetected,
    kDetectedUnreadable,
};

// Classifies `device_id` against `readings`: not detected when no
// reading matches, detected-unreadable when the matching reading has
// no temperature, and detected otherwise. Pure: inspects IDs and
// temperature presence only.
[[nodiscard]] SensorDetection sensor_detection(
    espidfcpp::OnewireDeviceId const& device_id,
    espidfcpp::Ds18b20Readings const& readings) noexcept;

// Slots never used by a known sensor: the mappings capacity less the
// number of known mappings. The Configure page renders these as
// empty placeholder rows.
[[nodiscard]] std::size_t empty_sensor_slots(
    SensorNameMappings const& mappings) noexcept;

}  // namespace thermo::logic
