// Tests for the single mode-switch mapping (`logic/mode_selection.hpp`, §3).
//
// The board exposes one mode switch: on means Configure, off means Run. The
// power switch is external to firmware, so there is no software Off mode. The
// mapping lives in a pure, `constexpr`, ESP-IDF-free header in `liblogic`
// precisely so it can be tested here without hardware: the stub board's `set()`
// is not needed, the switch state is passed in directly.
//
// Both switch states are covered, along with the `constexpr` contract and the
// printable mode names.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include "logic/mode.hpp"
#include "logic/mode_selection.hpp"
#include "unity.h"

namespace {

using thermo::espidfcpp::SwitchState;

constexpr SwitchState kOn = SwitchState::kOn;
constexpr SwitchState kOff = SwitchState::kOff;

}  // namespace

TEST_CASE("mode: switch on selects Configure", "[mode_selection]")
{
    const thermo::logic::Mode mode = thermo::logic::mode_from_switches(kOn);
    TEST_ASSERT_EQUAL(thermo::logic::Mode::kConfigure, mode);
}

TEST_CASE("mode: switch off selects Run", "[mode_selection]")
{
    const thermo::logic::Mode mode = thermo::logic::mode_from_switches(kOff);
    TEST_ASSERT_EQUAL(thermo::logic::Mode::kRun, mode);
}

// --- Contract ----------------------------------------------------------------

TEST_CASE("mode: mapping is constexpr", "[mode_selection]")
{
    // The mapping must stay usable at compile time (it is pure), which keeps
    // it free of logging, allocation, and reboot side effects.
    static_assert(thermo::logic::mode_from_switches(SwitchState::kOn) ==
                  thermo::logic::Mode::kConfigure);
    static_assert(thermo::logic::mode_from_switches(SwitchState::kOff) ==
                  thermo::logic::Mode::kRun);
    TEST_ASSERT_TRUE(true);  // The assertions above are the test.
}

TEST_CASE("mode: to_string names every mode", "[mode_selection]")
{
    // `mode_from_switches()` returns these values, so each must be printable
    // for the boot log.
    TEST_ASSERT_EQUAL_STRING(
        "Configure", thermo::logic::to_string(thermo::logic::Mode::kConfigure));
    TEST_ASSERT_EQUAL_STRING(
        "Run", thermo::logic::to_string(thermo::logic::Mode::kRun));
}
