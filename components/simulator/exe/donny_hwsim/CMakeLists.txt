cmake_minimum_required(VERSION 3.22)

# Build with:
#   scripts/dev.py build components/simulator/exe/donny_hwsim
#
# Run only through the privileged wifi service, which provides the host
# network namespace and capabilities the hwsim radios need:
#   scripts/dev.py wifi \
#       "components/simulator/exe/donny_hwsim/build_linux/donny_hwsim.elf"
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
        "The donny_hwsim project must be built inside the ESP-IDF dev "
        "container.\n"
        "The dev-container marker is missing, so this looks like a host "
        "invocation.\n"
        "Use:  scripts/dev.py build components/simulator/exe/donny_hwsim")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Select the real Linux driver before project() processes the components.
# Normal builds leave this unset and keep hal_stub's deterministic fake.
set(THERMO_WIFI_BACKEND "HWSIM" CACHE STRING
    "Linux WiFi backend: STUB (default) or HWSIM" FORCE)
set_property(CACHE THERMO_WIFI_BACKEND PROPERTY STRINGS STUB HWSIM)

# The reusable components live in the repo-root `components/` directory (the
# sml wrapper), which is not on this project's default search path (that would
# be `components/simulator/exe/donny_hwsim/components/`). The three HAL
# components live in `components/hal/`, the ESP-IDF C++ wrappers in
# `components/espidfcpp/`, the application logic in `components/logic/` and the
# simulator component beside this executable in `components/simulator/`, each
# of which needs its own entry: ESP-IDF scans a component directory one level
# deep, so a grouping directory is not descended into.
set(EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../../.."
    "${CMAKE_CURRENT_LIST_DIR}/../../../utility"
    "${CMAKE_CURRENT_LIST_DIR}/../../../hal"
    "${CMAKE_CURRENT_LIST_DIR}/../../../espidfcpp"
    "${CMAKE_CURRENT_LIST_DIR}/../../../logic"
    "${CMAKE_CURRENT_LIST_DIR}/../.."
)

# Vendored third-party components live in the repo-root `third_party/`, not
# under the simulator tree: that keeps them out of every directory
# `scripts/dev.py` formats, which is the point — vendored sources are copied
# verbatim from upstream and must not be reformatted.
#
# It names the *individual* components (`third_party/json`) rather than
# `third_party/` as a whole. `third_party/` also holds the `sml` git submodule
# (`third_party/sml`), whose upstream tree has its own `CMakeLists.txt` and a
# `test/` directory of sibling projects; scanning the directory would treat
# those as ESP-IDF components. The ESP-IDF face of sml is the wrapper
# component `components/sml`, found via `EXTRA_COMPONENT_DIRS` above, so the
# submodule itself is never on a component search path.
list(APPEND EXTRA_COMPONENT_DIRS
    "${CMAKE_CURRENT_LIST_DIR}/../../../../third_party/json")

# Restrict the component set to `main` (and its requirements) plus `hal_stub`
# and `hal_hwsim`. Without this the `linux` target also tries to build
# chip-specific components such as esp_driver_ana_cmpr, which have no linux
# implementation and fail to resolve. `hal_hwsim` selects the real Linux
# Wi-Fi driver in place of hal_stub's deterministic fake (see the
# THERMO_WIFI_BACKEND block above); `hal_stub`, `liblogic`, and
# `libsimulator` are listed explicitly because they are requirements of
# `main`.
set(COMPONENTS main hal_stub hal_hwsim liblogic libsimulator)

# GCC's static analyzer for this repository's C++ code only; the module
# explains why ESP-IDF and vendored components are excluded.
include("${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/gcc-analyzer.cmake")

# UBSan instruments our linux C++ code and aborts on the first finding; the
# module explains the target guard and why vendored code is excluded.
include("${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/ubsan.cmake")

# ASan adds heap and stack checks with pinned debug symbols; the module
# explains the target guard and the runtime options.
include("${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/asan.cmake")

# Warnings are errors in this repository's own code; the module
# explains the ESP-IDF defaults it overrides.
include("${CMAKE_CURRENT_LIST_DIR}/../../../../cmake/compiler-warnings.cmake")

# The ELF/app binary name derives from the project name: donny_hwsim.elf.
project(donny_hwsim)

# `BUILD_COMPONENTS` is populated by project(); all four flag helpers go
# on this repository's component targets only.
thermo_enable_gcc_analyzer()
thermo_enable_compiler_warnings()
thermo_enable_ubsan()
thermo_enable_asan()
