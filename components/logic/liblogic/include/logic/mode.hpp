// Operating modes selected by the single mode switch (§3).
//
// Part of the `liblogic` component: `Mode` describes the application's
// operating point, not any particular board, so the firmware, the host tests,
// and any other consumer share one definition.
//
// The power switch is external to the firmware: opening it removes power from
// the board, so no Off mode is observable in software. The board exposes
// the mode switch as a single `Switch`; `logic/mode_selection.hpp` maps
// its state onto these values.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>

namespace thermo::logic {

enum class Mode : std::uint8_t {
    kConfigure = 1,  // Mode switch on: HTTPS config server.
    kRun = 2,        // Mode switch off: sample/upload/deep-sleep loop.
};

[[nodiscard]] constexpr const char* to_string(Mode mode) noexcept
{
    switch (mode) {
        case Mode::kConfigure:
            return "Configure";
        case Mode::kRun:
            return "Run";
    }
    return "Unknown";
}

}  // namespace thermo::logic
