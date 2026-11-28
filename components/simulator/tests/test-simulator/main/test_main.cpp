// Host-based unit-test entry point for the simulator components.
//
// Built for the ESP-IDF `linux` target and executed natively (no hardware).
// The `TEST_CASE`s in `test_console_task.cpp` and `test_restore_hardware.cpp`
// exercise the component.
//
// Run with:
//   scripts/dev.py test-simulator     (or `test`, which runs every suite)
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdlib>

#include "unity.h"
#include "unity_test_runner.h"

// Unity requires these, even when empty.
void setUp(void) {}

void tearDown(void) {}

extern "C" void app_main(void)
{
    // `unity_run_all_tests()` runs every registered case (printing PASS/FAIL)
    // and returns; it does not terminate the process. Exit explicitly with a
    // non-zero status when any case failed so `idf.py`/CI/shell can detect it,
    // and so the host binary does not block waiting for further input.
    unity_run_all_tests();
    std::exit(Unity.TestFailures == 0 ? EXIT_SUCCESS : EXIT_FAILURE);
}
