// Tests for the stub aggregate `BoardStub` (`hal_stub`).
//
// `BoardStub` is a convenience aggregate for board-wide operations. These tests
// cover the *aggregate* contract — construction from `BoardPins`, `init_all()`,
// and the board-wide wake-cause reporting (§3.8).
//
// They run on the ESP-IDF `linux` target with Unity and link the pin-free
// `hal_stub` component (never `hal_board`). The board is deterministic, so no
// hardware is needed.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <concepts>
#include <utility>

#include <cstdint>

#include "hal/board_types.hpp"
#include "hal/sleep_types.hpp"
#include "hal_stub/board_stub.hpp"
#include "unity.h"

namespace {

// Convenience aliases for the shared HAL vocabulary.
using thermo::hal::BoardPins;
using thermo::hal::Gpio;
using thermo::hal::wake_cause_bit;
using thermo::hal::WakeCause;
using thermo::hal::WakeCauses;
using thermo::hal::woke_from;
using thermo::hal::stub::BoardStub;

// Pin numbers are irrelevant to the stub, but the board takes them for
// interface parity with the GPIO-backed implementation.
constexpr BoardPins kPins{
    .user_switch = Gpio{0},
};

BoardStub make_board()
{
    BoardStub b = BoardStub::create(kPins);
    TEST_ASSERT_EQUAL(ESP_OK, b.init_all());
    return b;
}

}  // namespace

// --- Construction / factory -------------------------------------------------

TEST_CASE("hal board: create() accepts the default BoardPins", "[hal_board]")
{
    // The defaults come from `hal/pin_map.hpp`; the stub ignores the pins, but
    // this proves `BoardStub::create({})` is usable on the reference wiring.
    // The pin values themselves are tested with the vocabulary that defines
    // them (`test-hal-common/main/test_hal_board_types.cpp`).
    BoardStub b = BoardStub::create({});
    TEST_ASSERT_EQUAL(ESP_OK, b.init_all());
}

TEST_CASE("hal board: create() returns a usable, inited board", "[hal_board]")
{
    BoardStub b = BoardStub::create(kPins);
    // init_all() always succeeds for the stub.
    TEST_ASSERT_EQUAL(ESP_OK, b.init_all());
}

TEST_CASE("hal board: init_all() is idempotent and returns ESP_OK",
          "[hal_board]")
{
    BoardStub b = make_board();
    TEST_ASSERT_EQUAL(ESP_OK, b.init_all());
    TEST_ASSERT_EQUAL(ESP_OK, b.init_all());
}

// --- Deep sleep (§3.8) ------------------------------------------------------

TEST_CASE("hal board: a fresh stub reports a cold boot, not a wake",
          "[hal_board]")
{
    const BoardStub b = make_board();
    // ESP-IDF reports BIT(ESP_SLEEP_WAKEUP_UNDEFINED) while running normally,
    // so the stub models a cold boot the same way.
    TEST_ASSERT_EQUAL_UINT32(wake_cause_bit(WakeCause::kUndefined),
                             b.sleep_get_wakeup_causes());
    TEST_ASSERT_TRUE(
        woke_from(b.sleep_get_wakeup_causes(), WakeCause::kUndefined));
    TEST_ASSERT_FALSE(
        woke_from(b.sleep_get_wakeup_causes(), WakeCause::kTimer));
}

TEST_CASE("hal board: set_wakeup_causes() overrides the modelled wake",
          "[hal_board]")
{
    BoardStub b = make_board();

    // Before any sleep the board is running normally, i.e. a cold boot.
    b.set_wakeup_causes(wake_cause_bit(WakeCause::kUndefined));
    TEST_ASSERT_EQUAL_UINT32(wake_cause_bit(WakeCause::kUndefined),
                             b.sleep_get_wakeup_causes());
    TEST_ASSERT_FALSE(
        woke_from(b.sleep_get_wakeup_causes(), WakeCause::kTimer));

    // A test can also force a wake without sleeping first.
    b.set_wakeup_causes(wake_cause_bit(WakeCause::kTimer));
    TEST_ASSERT_TRUE(woke_from(b.sleep_get_wakeup_causes(), WakeCause::kTimer));

    // Wake causes are a bitmap: several sources can fire at once.
    b.set_wakeup_causes(wake_cause_bit(WakeCause::kTimer) |
                        wake_cause_bit(WakeCause::kUndefined));
    TEST_ASSERT_TRUE(woke_from(b.sleep_get_wakeup_causes(), WakeCause::kTimer));
    TEST_ASSERT_TRUE(
        woke_from(b.sleep_get_wakeup_causes(), WakeCause::kUndefined));

    b.set_wakeup_causes(0);
    TEST_ASSERT_EQUAL_UINT32(0, b.sleep_get_wakeup_causes());
}

// --- The stub satisfies the shared concept ---------------------------------

TEST_CASE("hal board: stub BoardStub models BoardLike", "[hal_board]")
{
    static_assert(thermo::hal::BoardLike<BoardStub>);
    // create() must return the same concrete type (part of the concept).
    static_assert(std::same_as<decltype(BoardStub::create(kPins)), BoardStub>);
    static_assert(std::same_as<decltype(std::declval<BoardStub const&>()
                                            .sleep_get_wakeup_causes()),
                               WakeCauses>);
    TEST_ASSERT_EQUAL(ESP_OK, make_board().init_all());
}
