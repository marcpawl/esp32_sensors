// Build the Run-mode sensor sample from one bus scan and stored mappings.
//
// Part of the `liblogic` component: the mapping, ordering, and missing-reading
// rules are board-independent policy, so the firmware and the host tests share
// one implementation.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <expected>

#include "espidfcpp/ds18b20.hpp"
#include "logic/configuration_data.hpp"
#include "logic/payload.hpp"
#include "utility/temperature.hpp"

namespace thermo::logic {

// Build a sample with `sample_time` and `chip_temperature`.
//
// When `scan` failed, the sample has no temperature-sensor readings. When it
// succeeded, the rules are:
//   * each mapping in `mappings` order contributes one reading at its position,
//     using `effective_sensor_name()`; an absent or unreadable device carries
//     `kTempNull`;
//   * each detected device missing from `mappings` is appended in discovery
//     order using its uppercase ROM-ID name, while capacity remains; an
//     unreadable device carries `kTempNull`.
//
// The boot scan merges detected devices into `mappings` first, so the unmapped
// fallback is normally only used by direct callers.
[[nodiscard]] SensorsSample build_sensors_sample(
    std::chrono::sys_seconds sample_time,
    utility::CentiCelsius chip_temperature, SensorNameMappings const& mappings,
    std::expected<espidfcpp::Ds18b20Readings, espidfcpp::Ds18b20Error> const&
        scan) noexcept;

}  // namespace thermo::logic
