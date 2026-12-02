cmake_minimum_required(VERSION 3.22)

# Build and run with:
#   scripts/dev.py test-linux
# or directly in the container:
#   scripts/dev.py shell -C unit-tests/esp-idf-stability \
#       idf.py -B build_linux --preview set-target linux
#   scripts/dev.py shell -C unit-tests/esp-idf-stability \
#       idf.py -B build_linux build
#   ./unit-tests/esp-idf-stability/build_linux/esp-idf-stability.elf
#
# The build directory is named after the target (`build_linux`), like the
# other subprojects'.

# Fail fast when building on the host instead of inside the dev container.
# The dev image creates /etc/esp32-sensors-dev-container, and
# docker-compose.yml mounts it for the pinned image; requiring it keeps
# the toolchain reproducible and boxes the build/format/test workflow
# into the container documented in AGENTS.md.
if(NOT EXISTS "/etc/esp32-sensors-dev-container")
    message(FATAL_ERROR
        "The esp-idf-stability suite must be built inside the ESP-IDF dev "
        "container.\n"
        "The dev-container marker is missing, so this looks like a host "
        "invocation.\n"
        "Use:  scripts/dev.py test-linux")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# This project deliberately links no repository components: the suite tests
# ESP-IDF's own `linux` flash emulation, so a wrapper of ours must not sit
# between the test and the API it pins. Restricting `COMPONENTS` to `main`
# also keeps chip-only defaults (and `esp_wifi`) out of the host build.
set(COMPONENTS main)

# GCC's static analyzer for this repository's C++ code only; the module
# explains why ESP-IDF and vendored components are excluded.
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/gcc-analyzer.cmake")

# UBSan instruments our linux C++ code and aborts on the first finding; the
# module explains the target guard and why vendored code is excluded.
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/ubsan.cmake")

# ASan adds heap and stack checks with pinned debug symbols; the module
# explains the target guard and the runtime options.
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/asan.cmake")

# Warnings are errors in this repository's own code; the module
# explains the ESP-IDF defaults it overrides.
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/compiler-warnings.cmake")

# The test ELF is named after this project: esp-idf-stability.elf.
project(esp-idf-stability)

# `BUILD_COMPONENTS` is populated by project(); all four flag helpers go
# on this repository's component targets only.
thermo_enable_gcc_analyzer()
thermo_enable_compiler_warnings()
thermo_enable_ubsan()
thermo_enable_asan()
