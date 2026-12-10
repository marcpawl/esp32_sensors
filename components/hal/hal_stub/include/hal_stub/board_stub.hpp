// Hardware abstraction: the aggregate `BoardStub`, deterministic, pin-free stub
// for the host tests.
//
// The shared board vocabulary (`BoardPins`, `BoardLike`) lives in the
// header-only `hal_common` component (`hal/board_types.hpp`); this header adds
// the concrete `BoardStub` class. `hal_board` provides its own `Board` with the
// same shape (inline `create()` factory, `init_all()`, and board-wide
// operations).
//
// The stub's class is deliberately named `BoardStub` rather than `Board`: the
// two HAL implementations are mutually exclusive, so giving the stub its own
// name lets a project name the implementation it actually linked instead of
// relying on which aggregate-board header happened to be on the include path.
// Code that must work with either takes the `hal::BoardLike` template
// parameter.
//
// The board owns no peripheral driver after the 1-Wire bus moved to
// `libespidfcpp`. Wake-cause reporting (§3.8) is stubbed deterministically:
// `set_wakeup_causes()` controls what `sleep_get_wakeup_causes()` reports.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>

#include "hal/board_types.hpp"
#include "hal/sleep_types.hpp"

namespace thermo::hal::stub {

// Provides the board-wide operations for the stub.
class BoardStub {
  public:
    enum class Power : std::uint8_t { Off = 0, On };

    // `pins` describes the wiring; see `BoardPins`. The stub ignores the pin
    // numbers and touches no hardware — call init_all() for that.
    explicit BoardStub(BoardPins pins) noexcept;

    BoardStub(BoardStub const&) = delete;
    // Movable so `create()` (and containers/factories) can hand a BoardStub
    // back by value without needing guaranteed copy elision.
    BoardStub(BoardStub&&) noexcept = default;
    ~BoardStub() noexcept = default;
    BoardStub& operator=(BoardStub const&) = delete;
    BoardStub& operator=(BoardStub&&) = delete;

    // Builds a board for the given wiring. Same signature for the hardware and
    // stub implementations; call init_all() before using the board.
    [[nodiscard]] static BoardStub create(BoardPins pins) noexcept
    {
        return BoardStub(pins);
    }

    // Initializes the board-wide devices (all no-ops for the stub), returning
    // the first error encountered. Always succeeds for the stub.
    [[nodiscard]] esp_err_t init_all() noexcept;

    [[nodiscard]] Power power() const noexcept { return power_; }

    void set_power(Power power) noexcept { power_ = power; }

    // --- Wake cause (§3.8) -------------------------------------------------

    // The wake causes the current boot reports. Starts as a cold boot
    // (`WakeCause::kUndefined`, which is what ESP-IDF reports while running
    // normally); `set_wakeup_causes()` overrides it.
    [[nodiscard]] WakeCauses sleep_get_wakeup_causes() const noexcept;

    // Sets the wake causes reported by `sleep_get_wakeup_causes()` (stub only;
    // not part of the concept). Pass `0` for "no cause known" and
    // `wake_cause_bit(WakeCause::kUndefined)` for a cold boot.
    void set_wakeup_causes(WakeCauses causes) noexcept;

  private:
    // Wake causes reported by `sleep_get_wakeup_causes()`. A fresh stub
    // models a cold boot, which is what the real board reports while running
    // normally.
    WakeCauses wakeup_causes_ = wake_cause_bit(WakeCause::kUndefined);
    Power power_ = Power::Off;
};

static_assert(BoardLike<BoardStub>,
              "BoardStub must satisfy the BoardLike concept");

}  // namespace thermo::hal::stub
