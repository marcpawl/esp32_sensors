// Shared, implementation-free types for the aggregate Board — the
// board-wide operations shared by both board implementations.
//
// This header is the *single* definition of the board's vocabulary — the
// `BoardPins` description and the `BoardLike` concept — used by both board
// implementations:
//
//   - `hal_board` — real, GPIO-backed board operations.
//   - `hal_stub`  — deterministic, pin-free board operations used by the host
//     tests.
//
// Each implementation provides its own aggregate-board header
// (`hal_board/board.hpp` or `hal_stub/board_stub.hpp`) that includes this
// header and adds the concrete class, so there is exactly one definition of
// the shared contract and the two implementations cannot drift. (A project
// still links exactly one of `hal_board` / `hal_stub`, but both
// `REQUIRES hal_common`.)
//
// The board is a convenience aggregate for board-wide operations: it owns no
// peripheral driver after the 1-Wire bus moved to `libespidfcpp`. It reports
// why the last wake happened (a board-wide property, not a peripheral) and
// keeps the `init_all()` hook. Deep sleep is provided by
// `thermo::espidfcpp::deep_sleep()` instead of the board; the semantics of
// each device live in that device's own driver.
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
// `hal/pin_map.hpp`), so a caller on the reference hardware can build a board
// with `Board::create(BoardPins{})` and only override what differs (e.g. in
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

// Concept: a board type that provides the board-wide operations, plus an
// `init_all()`. Both implementations satisfy it, so a project can
// `static_assert` which implementation it linked in.
//
// Wake-cause reporting (§3.8) is part of the contract: the board reports why
// the last wake happened (`sleep_get_wakeup_causes()`). Entering deep sleep is
// provided by `thermo::espidfcpp::deep_sleep()` instead of the board. See
// `hal/sleep_types.hpp` for the wake-cause vocabulary.
template<typename T>
concept BoardLike =
    std::is_class_v<T> && requires(T& board, T const& const_board) {
        { T::create(BoardPins{}) } -> std::same_as<T>;
        { board.init_all() } -> std::same_as<esp_err_t>;
        { const_board.sleep_get_wakeup_causes() } -> std::same_as<WakeCauses>;
    };

}  // namespace thermo::hal
