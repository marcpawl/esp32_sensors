cmake_minimum_required(VERSION 3.22)

# ESP-IDF scans each EXTRA_COMPONENT_DIRS entry one level deep and includes
# every CMakeLists.txt it finds in script mode. This is an ESP-IDF *project*,
# not a component: returning here keeps a sibling from being parsed as one.
if(CMAKE_SCRIPT_MODE_FILE)
    return()
endif()

# The single host executable that runs all Unity cases linked from the
# test-case libraries. Chip-only cases stay out of this project.
#
# Build and run with:
#   scripts/dev.py test-linux unit-tests/unit-tests-linux
# or directly in the container:
#   scripts/dev.py shell -C unit-tests/unit-tests-linux \
#       idf.py -B build_linux --preview set-target linux
#   scripts/dev.py shell -C unit-tests/unit-tests-linux \
#       idf.py -B build_linux build
#   ./unit-tests/unit-tests-linux/build_linux/unit-tests-linux.elf

if(NOT EXISTS "/etc/esp32-sensors-dev-container")
    message(FATAL_ERROR
        "The unit-tests-linux project must be built inside the ESP-IDF dev "
        "container.\n"
        "The dev-container marker is missing, so this looks like a host "
        "invocation.\n"
        "Use:  scripts/dev.py test-linux unit-tests/unit-tests-linux")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Force-include the shared Unity failure hook into the unity component and
# every test-case library; all of them compile Unity headers independently.
add_compile_options(
    "$<$<COMPILE_LANGUAGE:C,CXX>:-include${CMAKE_CURRENT_LIST_DIR}/../unity_fail_fast.h>"
)

# Every grouping directory needs its own entry: ESP-IDF scans a component
# directory one level deep and does not descend into a grouping directory.
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../../components"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/utility"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/utility/tests"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/hal"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/espidfcpp"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/espidfcpp/tests"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/logic"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/logic/tests"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/simulator"
    "${CMAKE_CURRENT_LIST_DIR}/../../components/simulator/tests"
    "${CMAKE_CURRENT_LIST_DIR}/../../third_party/json"
)

# `components/simulator/tests` is deliberately absent from the chip driver:
# `libsimulatortestcases` requires the host-only simulator component.

# The linux target must not try to build chip-only components such as
# esp_driver_ana_cmpr, which have no linux implementation.
set(COMPONENTS main hal_stub libutilitytestcases libespidfcpptestcases
    liblogictestcases libsimulatortestcases)

include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/gcc-analyzer.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ubsan.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/asan.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/compiler-warnings.cmake")

project(unit-tests-linux)

thermo_enable_gcc_analyzer()
thermo_enable_compiler_warnings()
thermo_enable_ubsan()
thermo_enable_asan()
