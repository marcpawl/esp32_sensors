// Standalone assert-trigger program for thermo::espidfcpp::WifiRadio.
//
// The Unity tests (test_wifi_radio_assert_host.cpp) fork+exec this program with
// a case name and confirm the child aborts. Keeping the triggers separate means
// a teardown abort cannot take down the test runner.
//
// Usage: wifi_radio_assert <case-name>
//   * A valid case name runs the corresponding trigger, which aborts.
//   * A missing or unknown case name exits 0 (nothing to execute), so the
//     forking test can treat a *clean* exit as "the abort did not fire".
#include "assert_test_support.hpp"
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include "wifi_radio_assert_cases.hpp"

// `WifiRadio` pulls in the ESP-IDF `linux` FreeRTOS port, whose startup code
// references `app_main`. The trigger runs from `main` without starting the
// scheduler, so the reference only needs a definition.
extern "C" void app_main() {}

int main(int argc, char** argv)
{
    return assert_test_support::run_assert_program(
        argc, argv, wifi_radio_assert_cases::cases());
}
