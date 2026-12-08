// Standalone assert/behavior program for thermo::espidfcpp::deep_sleep.
//
// The Unity tests (test_deep_sleep.cpp) fork+exec this program with a case name
// and confirm the child exits 0 after sleeping or aborts on invalid input.
//
// Usage: deep_sleep_assert <case-name>
//   * A valid case name runs the corresponding trigger.
//   * A missing or unknown case name exits 0 (nothing to execute).
#include "assert_test_support.hpp"

#include "deep_sleep_assert_cases.hpp"

int main(int argc, char** argv)
{
    return assert_test_support::run_assert_program(
        argc, argv, deep_sleep_assert_cases::cases());
}
