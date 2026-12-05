cmake_minimum_required(VERSION 3.22)

# On-target death test: a real SoftAP is stopped behind the wrapper's back, so
# its liveness monitor must abort. Build and run with:
#   scripts/dev.py test-esp32 components/espidfcpp/tests/wifi_ap_death
#
# This is an ESP-IDF project, not a component; returning in script mode keeps a
# sibling CMakeLists from being parsed as a component.

if(CMAKE_SCRIPT_MODE_FILE)
    return()
endif()

if(NOT EXISTS "/etc/esp32-sensors-dev-container")
    message(FATAL_ERROR
        "The wifi_ap_death test must be built inside the ESP-IDF dev "
        "container.\nThe dev-container marker is missing, so this looks like "
        "a host invocation.")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Every grouping directory needs its own entry: ESP-IDF scans a component
# directory one level deep and does not descend into a grouping directory.
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../../.."
    "${CMAKE_CURRENT_LIST_DIR}/../../../utility"
    "${CMAKE_CURRENT_LIST_DIR}/../../../hal"
    "${CMAKE_CURRENT_LIST_DIR}/../../../espidfcpp"
)

set(COMPONENTS main libespidfcpp)

include("${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/gcc-analyzer.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/compiler-warnings.cmake")

project(wifi_ap_death)

thermo_enable_gcc_analyzer()
thermo_enable_compiler_warnings()
