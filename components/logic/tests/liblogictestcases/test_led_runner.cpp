// Host tests for the non-templated `LedRunner` and `LedTask`
// (components/logic/liblogic/include/logic/led_task.hpp).
//
// Both now work with the concrete `logic::Board`, whose LEDs are GPIO-backed on
// target and driven through the pin-free `hal_stub` driver on `linux`. `run()`
// never returns (it cycles until a new state is published) and blocks waiting
// for state messages on a FreeRTOS queue, so the cycle timing is exercised by
// a whole mocked firmware boot; here we cover the construction contract, that
// construction leaves the LEDs alone, and that publishing a state never blocks.
//
// These tests run on the ESP-IDF `linux` target with Unity and link `hal_stub`
// for the GPIO model (never `hal_board`).
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include "unity.h"
#include "unity_test_runner.h"

#include <type_traits>

#include "espidfcpp/softled.hpp"
#include "espidfcpp/softswitch.hpp"
#include "logic/board.hpp"
#include "logic/led_task.hpp"

namespace {

using GpioLedState = thermo::espidfcpp::LedState;
using thermo::espidfcpp::SoftLed;
using thermo::logic::Board;
using thermo::logic::LedState;
using thermo::logic::LedTask;
using thermo::logic::ledtask::LedRunner;

// --- The non-templated types satisfy their construction contracts -----------

TEST_CASE("led runner: binds a concrete board", "[led_runner]")
{
    // Both types take a `logic::Board&`; there is no template argument and no
    // default board. The runner is move-only, the task is neither copyable nor
    // movable once it owns its FreeRTOS handle.
    static_assert(std::is_constructible_v<LedRunner, Board&>);
    static_assert(std::is_move_constructible_v<LedRunner>);
    static_assert(!std::is_copy_constructible_v<LedRunner>);
    static_assert(!std::is_default_constructible_v<LedRunner>);

    static_assert(std::is_constructible_v<LedTask, Board&>);
    static_assert(!std::is_copy_constructible_v<LedTask>);
    static_assert(!std::is_move_constructible_v<LedTask>);
    static_assert(!std::is_default_constructible_v<LedTask>);
    TEST_PASS();
}

// --- The reset button follows its assigned pin ------------------------------

TEST_CASE("board: reset button follows its pin", "[led_runner]")
{
    using thermo::espidfcpp::SoftSwitch;
    using thermo::espidfcpp::SwitchState;

    Board board;
    SoftSwitch reset{board.reset_button()};

    reset.set(SwitchState::kOn);
    TEST_ASSERT_TRUE(board.reset_button().read() == SwitchState::kOn);

    reset.set(SwitchState::kOff);
    TEST_ASSERT_TRUE(board.reset_button().read() == SwitchState::kOff);
}

// --- Construction borrows the board without driving its LEDs ----------------

TEST_CASE("led runner: construction leaves the board's LEDs alone",
          "[led_runner]")
{
    Board board;
    SoftLed red{board.led_red()};
    SoftLed green{board.led_green()};

    LedRunner runner(board);

    TEST_ASSERT_TRUE(red.read() == GpioLedState::kOff);
    TEST_ASSERT_TRUE(green.read() == GpioLedState::kOff);
}

// --- Publishing a state never blocks ---------------------------------------

TEST_CASE("led runner: set_state overwrites pending states", "[led_runner]")
{
    Board board;
    LedRunner runner(board);

    // The queue has a single slot: publishing again overwrites the pending
    // state instead of blocking, so this is safe before the task starts.
    runner.set_state(LedState::kBoot);
    runner.set_state(LedState::kConfig);
    runner.set_state(LedState::kRun);
    runner.set_state(LedState::kOff);
}

}  // namespace
