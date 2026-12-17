#pragma once

// Unity calls TEST_ABORT for failed assertions, ignored cases, and TEST_PASS.
// Ignored and passing cases must still return to the runner and let later
// cases run, but a failure must abort the whole test process so Linux produces
// a SIGABRT core dump and ESP32 takes the panic/backtrace path. This header is
// force-included into every source of the consolidated test projects because
// the unity component itself compiles UnityFail/TEST_ABORT, while the test
// cases live in separate component libraries.
#include <setjmp.h>
#include <stdlib.h>

#define UNITY_TEST_ABORT()                \
    do {                                  \
        if (!Unity.CurrentTestFailed) {   \
            longjmp(Unity.AbortFrame, 1); \
        }                                 \
        abort();                          \
    } while (0)
