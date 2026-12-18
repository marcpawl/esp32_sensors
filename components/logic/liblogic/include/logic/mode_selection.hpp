// Maps the mode-switch state onto an operating mode (§3).
//
// The board exposes one mode switch on GPIO 1: on means Configure, off means
// Run. The separate power switch cuts power to the board, so it has no
// software mode. Interpreting the switch is logic, not hardware, so it lives
// here in the `liblogic` component rather than in the HAL.
//
// This header is deliberately free of chip-specific ESP-IDF dependencies (and
// of `reboot()`), so the mapping is pure, `constexpr`, and host-testable.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include "espidfcpp/switch.hpp"

#include "logic/mode.hpp"

namespace thermo::logic {

// Maps the mode-switch state to a mode (§3.2-§3.3).
//
// A closed switch drives GPIO 1 high and selects `Mode::kConfigure`; an open
// switch leaves it low and selects `Mode::kRun`. There is no software Off or
// invalid pole-pair state: power is removed by the separate power switch.
[[nodiscard]] constexpr Mode mode_from_switches(
    espidfcpp::SwitchState mode_switch) noexcept
{
    if (mode_switch == espidfcpp::SwitchState::kOn) {
        return Mode::kConfigure;
    }
    return Mode::kRun;
}

}  // namespace thermo::logic
