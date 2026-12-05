// Configure-mode entry point (§3.2, §5, §6).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include "hal/board_types.hpp"
#include "hal_board/board.hpp"
#include "logic/led_task.hpp"

namespace thermo {

// Runs the Configure-mode workflow:
//   - both LEDs solid (§7)
//   - Wi-Fi AP starts (§3.2)
//   - HTTPS server serves the config UI on port 443 (§6)
//
// `led_task` drives the LED indication for the duration of Configure mode.
//
// The ESP32 will reboot when the switch is changed, otherwise we
// stay in Configure mode. Defined in configure_mode.cpp.
[[noreturn]] void run_configure_mode(logic::LedTask& led_task) noexcept;

}  // namespace thermo
