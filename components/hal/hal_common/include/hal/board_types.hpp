#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <concepts>
#include <type_traits>

#include "hal/pin_map.hpp"
#include "hal/sleep_types.hpp"

namespace thermo::hal {

// GPIO assignment (and labels) needed to build a Board. Passing one aggregate
// keeps `create()` readable and lets a caller document the wiring in one place.
//
// The GPIO defaults are the real development-board pin map (§2.4, defined in
// `hal/pin_map.hpp`), so a caller can build a board with
// `BoardStub::create(BoardPins{})` and only override what differs (e.g. in
// tests, where the pins are ignored).
struct BoardPins {
    // Plain (user) switch input pin. The reference board has no dedicated
    // switch, so this defaults to GPIO 0 and callers should set it explicitly
    // if wired.
    Gpio user_switch{};
    // Mode-selection switch pins, one per mode-sense pole. ESP-IDF has no
    // direct notion of the 3-position (DPDT) switch, so the board reports each
    // sense pole as an independent switch; mapping the pair to a mode is logic
    // (§3.1).
    Gpio config_switch = pins::kConfig;
    Gpio run_switch = pins::kRun;
};

}  // namespace thermo::hal
