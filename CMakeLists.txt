cmake_minimum_required(VERSION 3.22)

# Repository root — NOT an ESP-IDF project.
#
# The root holds the documentation, the shared `components/` directory, the dev
# tooling (scripts/, Docker*, .devcontainer/, .idea/), and the subprojects.
# Each subproject is a standalone ESP-IDF project with its own `CMakeLists.txt`,
# `sdkconfig.defaults`, and build directory inside its own folder:
#
#   mcgowan/         ESP32-S3 firmware (hal_board)   -> mcgowan/build_esp32s3/mcgowan.bin
#   components/hal/tests/test-hal-stub/
#                    host tests for components/hal/hal_stub, `linux`
#                                             -> .../test-hal-stub/build_linux/
#   components/hal/tests/test-hal-common/
#                    host tests for components/hal/hal_common, `linux`
#                                            -> .../test-hal-common/build_linux/
#   components/utility/tests/test-utility/
#                    host tests for components/utility/libutility, `linux`
#                                           -> .../test-utility/build_linux/
#   components/logic/tests/test-logic/
#                    host unit tests, `linux` target (hal_stub)
#                                                -> .../test-logic/build_linux/
#   components/espidfcpp/tests/test-espidf-cpp-linux/
#                    host tests for components/espidfcpp/libespidfcpp, `linux`
#                                        -> .../test-espidf-cpp-linux/build_linux/
#   components/espidfcpp/tests/test-espidf-cpp-esp32/
#                    on-target tests for the same wrappers, ESP32-S3
#                                        -> .../test-espidf-cpp-esp32/build_esp32s3/
#   components/simulator/tests/test-simulator/
#                    host tests for components/simulator/libsimulator, `linux`
#                                             -> .../test-simulator/build_linux/
#   components/simulator/exe/donny/
#                    linux-emulated application (hal_stub, `linux`)
#                                              -> .../donny/build_linux/
#   components/hal/tests/esp_timer/stub/
#                    esp_timer host tests, `linux` target
#                                    -> .../esp_timer/stub/build_linux/
#   components/hal/tests/esp_timer/board/
#                    esp_timer on-target tests, ESP32-S3
#                                   -> .../esp_timer/board/build_esp32s3/
#   unit-tests/unit-tests-linux/
#                    consolidated host Unity runner, `linux`
#                            -> unit-tests/unit-tests-linux/build_linux/
#   unit-tests/unit-tests-esp32/
#                    consolidated on-target Unity runner, ESP32-S3
#                         -> unit-tests/unit-tests-esp32/build_esp32s3/
#
# This file only aggregates them, so ONE build covers all of them. It is plain
# CMake (no repo-root sdkconfig): each target invokes `idf.py` for its
# subproject, and idf.py reads that subproject's committed defaults (target,
# Wi-Fi, HTTPS, ...) so nothing depends on IDF's ambient defaults.
#
# Build everything (container-only; see AGENTS.md):
#   scripts/dev.py build              # all subprojects
#   scripts/dev.py build mcgowan      # just the firmware
#
# or directly:
#   docker compose run --rm dev     cmake -B build_root && cmake --build build_root
#   docker compose run --rm dev     cmake -B build_root -DSUBPROJECTS="mcgowan" \
#                                   && cmake --build build_root
#
# Every target in this file is prefixed with its subproject name (e.g.
# mcgowan_build, test-hal-stub_build, test-hal-common_build, test-logic_build,
# test-espidf-cpp-linux_build, test-simulator_build, donny_build,
# unit-tests-linux_build, unit-tests-esp32_build) so it cannot collide
# with another target in this project,
# with names CMake / ESP-IDF define for themselves (test, build_test, ...), or
# with a subproject directory name.

if(NOT EXISTS "/etc/esp32-sensors-dev-container")
    message(FATAL_ERROR
        "This project must be built inside the ESP-IDF dev container.\n"
        "The dev-container marker is missing, so this looks like a host "
        "invocation.\n"
        "Use:  scripts/dev.py build\n"
        "or:   docker compose run --rm dev cmake -B build_root")
endif()

# The remote CLion backend is started by the Toolbox agent without a login
# shell, so IDF_PATH/IDF_TOOLS_PATH may be absent. Default them to the
# locations the image bakes in (docker/esp-idf-profile.sh). The marker check
# above still guarantees this is the dev container.
if(NOT DEFINED ENV{IDF_PATH})
    set(ENV{IDF_PATH} "/opt/esp/idf")
endif()
if(NOT DEFINED ENV{IDF_TOOLS_PATH})
    set(ENV{IDF_TOOLS_PATH} "/opt/esp")
endif()
if(NOT EXISTS "$ENV{IDF_PATH}/export.sh")
    message(FATAL_ERROR
        "IDF_PATH ($ENV{IDF_PATH}) has no export.sh; expected the ESP-IDF "
        "checkout baked into the dev container.")
endif()

# Every idf.py invocation below goes through scripts/idf.sh, which establishes
# the ESP-IDF environment when the caller did not inherit it. That matters
# because this project is configured and built by CLion in the same container:
# the IDE's processes get the bare container environment (IDF_PATH and
# IDF_TOOLS_PATH, but none of the variables export.sh derives), and idf.py
# aborts with "TypeError: ... got 'NoneType'" on an unset ESP_IDF_VERSION
# before it touches the project. See scripts/idf.sh for the details.
set(IDF_RUNNER "${CMAKE_CURRENT_SOURCE_DIR}/scripts/idf.sh")

project(esp32_sensors_subprojects NONE)

# Which subprojects to build. Default: all of them.
set(SUBPROJECTS
    "mcgowan;test-utility;test-hal-stub;test-hal-common;test-logic;test-espidf-cpp-linux;test-espidf-cpp-esp32;test-simulator;donny;test-esp_timer-stub;test-esp_timer-board;unit-tests-linux;unit-tests-esp32"
    CACHE STRING
    "Subprojects to build: mcgowan, test-utility, test-hal-stub, test-hal-common, test-logic, test-espidf-cpp-linux, test-espidf-cpp-esp32, test-simulator, donny, test-esp_timer-stub, test-esp_timer-board, unit-tests-linux, unit-tests-esp32")
set_property(CACHE SUBPROJECTS PROPERTY STRINGS
    mcgowan test-utility test-hal-stub test-hal-common test-logic
    test-espidf-cpp-linux test-espidf-cpp-esp32 test-simulator donny
    test-esp_timer-stub test-esp_timer-board
    unit-tests-linux unit-tests-esp32)

# GCC static analyzer for the C++ subprojects. Off by default; pass
# `-DTHERMO_GCC_ANALYZER=ON` to put the flags in the compile databases.
# `scripts/dev.py build --analyzer` reconfigures with this option and runs the
# analyzer as a static check, without building or linking.
option(THERMO_GCC_ANALYZER
    "Enable GCC's static analyzer for the C++ subprojects" OFF)

set(KNOWN_SUBPROJECTS
    mcgowan test-utility test-hal-stub test-hal-common test-logic
    test-espidf-cpp-linux test-espidf-cpp-esp32 test-simulator donny
    test-esp_timer-stub test-esp_timer-board
    unit-tests-linux unit-tests-esp32)
foreach(sub IN LISTS SUBPROJECTS)
    if(NOT sub IN_LIST KNOWN_SUBPROJECTS)
        message(FATAL_ERROR
            "Unknown subproject '${sub}'. Known subprojects: "
            "${KNOWN_SUBPROJECTS}")
    endif()
endforeach()

# idf.py and its Python environment live in IDF_PATH/tools. Putting it on PATH
# here is a convenience for interactive use of this build tree; the targets do
# not depend on it, because scripts/idf.sh adds it (and the rest of the ESP-IDF
# environment) itself.
set(ENV{PATH} "$ENV{IDF_PATH}/tools:$ENV{PATH}")

# One `<subproject>_build` target per subproject. It runs idf.py in the
# subproject directory (`-C`) with the build tree inside that directory
# (`-B`); both are absolute so they resolve the same from the root and from
# inside the subproject directory. Each remaining argument is one idf.py
# invocation: a `|`-separated `SUBCOMMAND|arg|arg` string (e.g. "build" or
# "--preview|set-target|linux"), run in order. `|` (not `;`) separates the
# words because `;` is CMake's list separator; the invocations are `;`-separated
# in turn. A `set-target` step is skipped when the build tree already records
# that target. One target per subproject keeps its name unique.
function(_idf_subproject name dir build_dir)
    # idf.py is run through scripts/idf.sh rather than directly: the wrapper
    # guarantees the ESP-IDF environment, which an IDE-launched build does not
    # inherit (see the IDF_RUNNER comment above).
    # `name` is the aggregate target name (${name}_build) and the subproject
    # identifier; `dir` is the subproject's directory relative to the repo root.
    set(common
        "${IDF_RUNNER}"
        idf.py
        -C "${CMAKE_CURRENT_SOURCE_DIR}/${dir}"
        -B "${CMAKE_CURRENT_SOURCE_DIR}/${dir}/${build_dir}"
        "-DTHERMO_GCC_ANALYZER=${THERMO_GCC_ANALYZER}"
        --no-hints)
    # `idf.py set-target` deletes the build tree's ninja dependency log, so
    # running it before every build recompiles every translation unit. Read
    # the target ESP-IDF recorded in the cache and skip the step when the tree
    # is already configured for it.
    set(configured_target "")
    set(cache "${CMAKE_CURRENT_SOURCE_DIR}/${dir}/${build_dir}/CMakeCache.txt")
    if(EXISTS "${cache}")
        file(STRINGS "${cache}" target_lines REGEX "^IDF_TARGET:")
        foreach(line IN LISTS target_lines)
            string(REGEX REPLACE "^IDF_TARGET:[^=]*=([^\r\n]+).*" "\\1"
                configured_target "${line}")
        endforeach()
    endif()

    set(commands)
    foreach(step IN LISTS ARGN)
        string(REPLACE "|" ";" words "${step}")
        list(LENGTH words word_count)
        if(word_count GREATER 2)
            list(GET words 0 first_word)
            list(GET words 1 second_word)
            list(GET words 2 requested_target)
            if(first_word STREQUAL "--preview"
                    AND second_word STREQUAL "set-target"
                    AND requested_target STREQUAL configured_target)
                continue()
            endif()
        endif()
        list(APPEND commands COMMAND ${common} ${words})
    endforeach()
    add_custom_target(${name}_build ALL
        ${commands}
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/${dir}"
        COMMENT "${name}: build (${dir}/${build_dir})"
        VERBATIM
    )
endfunction()

# --- mcgowan: ESP32-S3 firmware (mcgowan.bin) -> target mcgowan_build ------
if(mcgowan IN_LIST SUBPROJECTS)
    _idf_subproject(mcgowan mcgowan build_esp32s3 "build")
endif()

# --- test-utility: libutility container tests (linux) -> target *_build ---
# Same `linux` target rules as `test-logic/`; built (not run) here, since
# running is `scripts/dev.py test-utility`'s job (`test` runs every suite).
if(test-utility IN_LIST SUBPROJECTS)
    _idf_subproject(test-utility components/utility/tests/test-utility
        build_linux "--preview|set-target|linux" "build")
endif()

# --- test-hal-stub: hal_stub device tests (linux) -> target *_build ------
# Same `linux` target rules as `test-logic/`; built (not run) here, since running is
# `scripts/dev.py test-hal-stub`'s job (`test` runs every host suite).
if(test-hal-stub IN_LIST SUBPROJECTS)
    _idf_subproject(test-hal-stub components/hal/tests/test-hal-stub build_linux
        "--preview|set-target|linux" "build")
endif()

# --- test-hal-common: hal_common vocabulary tests (linux) -> *_build ------
# Same `linux` target rules as `test-logic/`; built (not run) here, since running is
# `scripts/dev.py test-hal-common`'s job (`test` runs every host suite).
if(test-hal-common IN_LIST SUBPROJECTS)
    _idf_subproject(test-hal-common components/hal/tests/test-hal-common build_linux
        "--preview|set-target|linux" "build")
endif()

# --- test-logic: host unit tests (linux target) -> target test-logic_build ---
# Every `linux` project keeps a fresh build tree pointed at linux: the helper
# runs `set-target` only until the tree's cache records that target.
if(test-logic IN_LIST SUBPROJECTS)
    _idf_subproject(test-logic components/logic/tests/test-logic
        build_linux "--preview|set-target|linux" "build")
endif()

# --- test-espidf-cpp-linux: host tests for libespidfcpp (linux) -> *_build ------
# Same `linux` target rules as `test-logic/`; built (not run) here, since running is
# `scripts/dev.py test-linux components/espidfcpp/tests/test-espidf-cpp-linux`'s
# job (`test-linux` with no directory runs every host suite).
if(test-espidf-cpp-linux IN_LIST SUBPROJECTS)
    _idf_subproject(test-espidf-cpp-linux components/espidfcpp/tests/test-espidf-cpp-linux
        build_linux "--preview|set-target|linux" "build")
endif()

# --- test-espidf-cpp-esp32: shared wrapper cases on ESP32-S3 -> *_build ----
if(test-espidf-cpp-esp32 IN_LIST SUBPROJECTS)
    _idf_subproject(test-espidf-cpp-esp32
        components/espidfcpp/tests/test-espidf-cpp-esp32
        build_esp32s3 "build")
endif()

# --- test-simulator: simulator component tests (linux) -> *_build ---------
# Same `linux` target rules as `test-logic/`; built (not run) here, since
# running is `scripts/dev.py test-simulator`'s job (`test` runs every suite).
if(test-simulator IN_LIST SUBPROJECTS)
    _idf_subproject(test-simulator components/simulator/tests/test-simulator
        build_linux "--preview|set-target|linux" "build")
endif()

# --- donny: linux-emulated application (linux) -> target donny_build -------
# Same `linux` target rules as the host test projects.
if(donny IN_LIST SUBPROJECTS)
    _idf_subproject(donny components/simulator/exe/donny
        build_linux "--preview|set-target|linux" "build")
endif()

# --- test-esp_timer-stub: esp_timer host tests (linux) -> *_build ---------
# Same `linux` target rules as the host test projects; built (not run) here,
# since running means executing the ELF from its build tree.
if(test-esp_timer-stub IN_LIST SUBPROJECTS)
    _idf_subproject(test-esp_timer-stub components/hal/tests/esp_timer/stub
        build_linux "--preview|set-target|linux" "build")
endif()

# --- test-esp_timer-board: esp_timer on-target tests -> *_build -----------
# ESP32-S3 image, like the firmware: it needs a board to run, but it builds
# without one.
if(test-esp_timer-board IN_LIST SUBPROJECTS)
    _idf_subproject(test-esp_timer-board components/hal/tests/esp_timer/board
        build_esp32s3 "build")
endif()

# --- unit-tests-linux: consolidated host Unity runner -> *_build ----------
if(unit-tests-linux IN_LIST SUBPROJECTS)
    _idf_subproject(unit-tests-linux unit-tests/unit-tests-linux build_linux
        "--preview|set-target|linux" "build")
endif()

# --- unit-tests-esp32: consolidated on-target Unity runner -> *_build ----
if(unit-tests-esp32 IN_LIST SUBPROJECTS)
    _idf_subproject(unit-tests-esp32 unit-tests/unit-tests-esp32
        build_esp32s3 "build")
endif()
