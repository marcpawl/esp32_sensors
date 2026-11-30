cmake_minimum_required(VERSION 3.22)

# Opt-in Linux WiFi integration: builds one executable that brings up a
# mac80211_hwsim AP and station through `espidfcpp::WifiRadio`.
#
#   scripts/dev.py build components/simulator/exe/wifi_hwsim
#   scripts/dev.py wifi \
#       "components/simulator/exe/wifi_hwsim/build_linux/wifi_hwsim.elf"
#
# The root aggregator builds it so normal build and analyzer gates cover the
# sources; running it is opt-in through the privileged `wifi` compose service.
# `test-linux` deliberately does not execute it.
#
# Fail fast when building on the host instead of inside the dev container.
if(NOT EXISTS "/etc/esp32-sensors-dev-container")
    message(FATAL_ERROR
        "The wifi_hwsim project must be built inside the ESP-IDF dev "
        "container.\nUse:  scripts/dev.py build "
        "components/simulator/exe/wifi_hwsim")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Select the real Linux driver before project() processes the components.
# Normal builds leave this unset and keep hal_stub's deterministic fake.
set(THERMO_WIFI_BACKEND "HWSIM" CACHE STRING
    "Linux WiFi backend: STUB (default) or HWSIM" FORCE)
set_property(CACHE THERMO_WIFI_BACKEND PROPERTY STRINGS STUB HWSIM)

# ESP-IDF scans a component directory one level deep, so every grouping
# directory needs its own entry.
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../../.."
    "${CMAKE_CURRENT_LIST_DIR}/../../../utility"
    "${CMAKE_CURRENT_LIST_DIR}/../../../hal"
    "${CMAKE_CURRENT_LIST_DIR}/../../../espidfcpp"
)

set(COMPONENTS main hal_stub hal_hwsim libespidfcpp)
set(EXCLUDE_COMPONENTS hal_board)

include("${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/gcc-analyzer.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/ubsan.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/asan.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/compiler-warnings.cmake")

project(wifi_hwsim)

thermo_enable_gcc_analyzer()
thermo_enable_compiler_warnings()
thermo_enable_ubsan()
thermo_enable_asan()
