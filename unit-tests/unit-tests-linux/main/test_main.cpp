// Host-side entry point for the consolidated Unity cases.
//
// The cases are registered by the test-case libraries linked WHOLE_ARCHIVE by
// this project. Exiting with Unity's failure count lets the shell and CI see a
// failing case.
//
// Build and run with:
//   scripts/dev.py test-linux unit-tests/unit-tests-linux
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdlib>

#include "ordered_runner.hpp"

// Unity requires these, even when empty.
void setUp(void) {}

void tearDown(void) {}

extern "C" void app_main(void)
{
    thermo::unit_tests::run_all_tests_in_layer_order();
    std::exit(Unity.TestFailures == 0 ? EXIT_SUCCESS : EXIT_FAILURE);
}
