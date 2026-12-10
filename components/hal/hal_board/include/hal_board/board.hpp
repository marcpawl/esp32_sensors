// Hardware abstraction: the aggregate Board, real, GPIO-backed implementation
// for the development board.
//
// The shared board vocabulary (`BoardPins`, `BoardLike`) lives in the
// header-only `hal_common` component (`hal/board_types.hpp`); this header adds
// the concrete `Board` class. `hal_stub` provides an identical `Board` (same
// inline `create()` factory, `init_all()`, and board-wide operations) whose
// devices are the pin-free stubs, so a project can link either one and include
// its own aggregate-board header (`hal_board/board.hpp` or
// `hal_stub/board_stub.hpp`).
//
// The board carries nothing beyond board-wide behaviour: `init_all()` and
// reporting why the last wake happened (§3.8). The DS18B20 bus is owned by
// `thermo::espidfcpp::Ds18b20`, not the board, and deep sleep itself is
// provided by `thermo::espidfcpp::deep_sleep()`.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include "hal/board_types.hpp"
#include "hal/sleep_types.hpp"

namespace thermo::hal::board {

// Provides the board-wide operations for the reference board.
class Board {
  public:
    // `pins` describes the wiring; see `BoardPins`. Does not touch any
    // hardware — call init_all() for that.
    explicit Board(BoardPins pins) noexcept;

    Board(Board const&) = delete;
    // Movable so `create()` (and containers/factories) can hand a Board back by
    // value without needing guaranteed copy elision.
    Board(Board&&) noexcept = default;
    ~Board() noexcept = default;
    Board& operator=(Board const&) = delete;
    Board& operator=(Board&&) = delete;

    // Builds a board for the given wiring. Same signature for the hardware and
    // stub implementations; call init_all() before using the board.
    [[nodiscard]] static Board create(BoardPins pins) noexcept
    {
        return Board(pins);
    }

    // Initializes the board-wide devices, returning the first error
    // encountered (and stopping there). Call once before using the board.
    [[nodiscard]] esp_err_t init_all() noexcept;

    // The wake sources that caused the last wake from sleep (§3.8), as the
    // ESP-IDF bitmap. Consulted on boot; a cold boot reports only
    // `WakeCause::kUndefined`.
    [[nodiscard]] WakeCauses sleep_get_wakeup_causes() const noexcept;
};

static_assert(BoardLike<Board>, "Board must satisfy the BoardLike concept");

}  // namespace thermo::hal::board
