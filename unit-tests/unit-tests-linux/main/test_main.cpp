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

#include <sys/resource.h>

#include "ordered_runner.hpp"

namespace {

void enable_core_dumps()
{
    rlimit limit{};
    if (getrlimit(RLIMIT_CORE, &limit) == 0 &&
        limit.rlim_cur < limit.rlim_max) {
        limit.rlim_cur = limit.rlim_max;
        setrlimit(RLIMIT_CORE, &limit);
    }
}

}  // namespace

// Unity requires these, even when empty.
void setUp(void) {}

void tearDown(void) {}

extern "C" void app_main(void)
{
    // A failing assertion calls abort(); raise the soft limit so the host can
    // actually write the core dump when its hard limit allows it.
    enable_core_dumps();
    thermo::unit_tests::run_all_tests_in_layer_order();
    std::exit(Unity.TestFailures == 0 ? EXIT_SUCCESS : EXIT_FAILURE);
}
