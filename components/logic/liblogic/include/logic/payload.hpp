// Spreadsheet upload body formatting (§9).
//
// Part of the `liblogic` component: the wire contract with the remote collector
// is board-independent, so the firmware and the host tests share one
// implementation. Deliberately free of ESP-IDF dependencies so it builds for
// the `linux` target. All formatting rules come from §9.1 (structure) and
// §9.3 (temperature serialization).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>

#include <cstdint>

#include "logic/limits.hpp"
#include "utility/static_string.hpp"
#include "utility/static_vector.hpp"
#include "utility/temperature.hpp"

namespace thermo::logic {

using SensorName = utility::static_string<limits::kMaxSensorNameLength>;

struct SensorReading {
    SensorName name_;
    utility::CentiCelsius temperature_;
};

// Set of readings from the sensors at a timepoint.
struct SensorsSample {
    // When were the samples collected, as whole seconds since the Unix epoch.
    // The NTP-synchronized `system_clock` supplies it; the receiver wants an
    // integer epoch second, so no sub-second part is kept.
    std::chrono::sys_seconds sample_time_;

    utility::CentiCelsius chip_temperature_;

    // Readings from temperature sensors.
    utility::static_vector<SensorReading, limits::kSensorCount>
        temperature_sensors_;
};

using Payload = utility::static_string<limits::kMaxPayloadBytes>;

Payload build_json(SensorsSample const& sample) noexcept;

}  // namespace thermo::logic
