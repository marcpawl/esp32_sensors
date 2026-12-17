cmake_minimum_required(VERSION 3.22)

# ESP-IDF scans each EXTRA_COMPONENT_DIRS entry one level deep and includes
# every CMakeLists.txt it finds in script mode. This is an ESP-IDF *project*,
# not a component: returning here keeps a sibling from being parsed as one.
if(CMAKE_SCRIPT_MODE_FILE)
    return()
endif()

# The on-target executable for the chip-safe Unity cases. Host-only cases stay
# in the test-case libraries but are excluded from this target.
#
# Build with:
#   scripts/dev.py build unit-tests/unit-tests-esp32
# Flash and run with:
#   scripts/dev.py test-esp32 unit-tests/unit-tests-esp32

if(NOT EXISTS "/etc/esp32-sensors-dev-container")
    message(FATAL_ERROR
        "The unit-tests-esp32 project must be built inside the ESP-IDF dev "
        "container.\n"
        "The dev-container marker is missing, so this looks like a host "
        "invocation.")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Force-include the shared Unity failure hook into the unity component and
# every test-case library; all of them compile Unity headers independently.
add_compile_options(
    "$<$<COMPILE_LANGUAGE:C,CXX>:-include${CMAKE_CURRENT_LIST_DIR}/../unity_fail_fast.h>"
)

# Every grouping directory needs its own entry: ESP-IDF scans a component
# directory one level deep and does not descend into a grouping directory.
# libsimulator is host-only and its grouping directory is deliberately absent.
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../../components"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/utility"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/utility/tests"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/hal"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/espidfcpp"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/espidfcpp/tests"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/logic"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/logic/tests"
)

# This project must use the GPIO-backed HAL; hal_stub cannot link on the chip.
set(COMPONENTS main libutilitytestcases libespidfcpptestcases
    liblogictestcases)
set(EXCLUDE_COMPONENTS hal_stub)

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/gcc-analyzer.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/compiler-warnings.cmake")

project(unit-tests-esp32)

thermo_enable_gcc_analyzer()
thermo_enable_compiler_warnings()
