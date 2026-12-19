# The test-case libraries own every chip-safe Unity registration; this
# component only supplies the runner. Each library keeps its cases with
# WHOLE_ARCHIVE so the registrations survive linking even though the runner
# never names them.

idf_component_register(
    SRCS
        "test_main.cpp"
    INCLUDE_DIRS
        "."
        "${CMAKE_CURRENT_LIST_DIR}/../.."
    PRIV_REQUIRES
        unity
        freertos
        libutilitytestcases
        libespidfcpptestcases
        liblogictestcases
)

# Attach the shared headers to the target so CLion's file API sees them.
target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../../ordered_runner.hpp"
    "${CMAKE_CURRENT_LIST_DIR}/../../unity_fail_fast.h"
)
