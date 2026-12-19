// Entry point for the on-target Unity cases.
//
// The cases are registered by the chip-safe test-case libraries linked
// WHOLE_ARCHIVE by this project. A board cannot report an exit status, so the
// result is printed as a sentinel for test.py to read.
//
// Build and run with:
//   scripts/dev.py test-esp32 unit-tests/unit-tests-esp32
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdio>

#include "ordered_runner.hpp"

namespace {

// The suite runs on the main task and does not otherwise block. Under Wokwi
// the cases take longer than the 5-second task watchdog timeout, so give the
// idle task a tick after each case to reset the watchdog.
void yield_to_idle()
{
    vTaskDelay(1);
}

}  // namespace

// Unity requires these, even when empty.
void setUp(void) {}

void tearDown(void) {}

extern "C" void app_main(void)
{
    thermo::unit_tests::run_all_tests_in_layer_order(yield_to_idle);

    const int failures = static_cast<int>(Unity.TestFailures);
    std::printf("unit-tests-esp32: %d failure(s)\n", failures);
    std::printf("UNIT_TESTS_ESP32: %s\n", failures == 0 ? "PASS" : "FAIL");
    std::fflush(stdout);
}
