# This component must never require a concrete board implementation: host and
# simulator projects link `hal_stub` for the GPIO mock, while the firmware's
# GPIO-backed devices call the ESP-IDF GPIO API directly (see the
# `EXCLUDE_COMPONENTS` lines in the subproject CMakeLists.txt files).
#
# The GPIO-backed devices call the ESP-IDF GPIO API directly. On the chip this
# needs `esp_driver_gpio`; on `linux` that component is empty, so the mock
# header and definitions come from `hal_stub` instead.
#
# FreeRTOS, logging, and `esp_common` come from ESP-IDF's common requirements
# (the same reason `libespidfcpp` lists no dependencies).
#
# Add new .cpp files under SRCS below; consumers already `REQUIRES liblogic`,
# so nothing else needs to change.

if(IDF_TARGET STREQUAL "linux")
    set(GPIO_DEPENDENCY hal_stub)
else()
    set(GPIO_DEPENDENCY esp_driver_gpio)
endif()

# The embedded version is the branch name and UTC build date, matching the
# tag the release workflow publishes (for example v0.1-20261219).
execute_process(
    COMMAND git rev-parse --abbrev-ref HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}"
    OUTPUT_VARIABLE thermo_branch
    OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE thermo_branch_result
    ERROR_QUIET
)
if(NOT thermo_branch_result EQUAL 0 OR thermo_branch STREQUAL ""
   OR thermo_branch STREQUAL "HEAD")
    set(thermo_branch "v0.0")
endif()
string(TIMESTAMP thermo_date "%Y%m%d" UTC)
set(thermo_firmware_version "${thermo_branch}-${thermo_date}")

idf_component_register(
    SRCS
        "src/application.cpp"
        "src/configuration_data.cpp"
        "src/configuration_validation.cpp"
        "src/connectivity_test.cpp"
        "src/web/configuration_page.cpp"
        "src/web/configuration_submission.cpp"
        "src/web/configuration_web.cpp"
        "src/firmware_version.cpp"
        "src/rtc_buffer.cpp"
        "src/receiver_response.cpp"
        "src/self_signed_cert.cpp"
        "src/sensor_configuration.cpp"
        "src/sensor_sample.cpp"
        "src/payload.cpp"
        "src/reboot.cpp"
        "src/interrupt_handle.cpp"
        "src/led_task.cpp"
        "src/ntp_schedule.cpp"
        "src/ota_update.cpp"
        "src/wifi_configuration.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        libespidfcpp
	hwconfig
        # `logic/rtc_state.hpp` names `utility::static_vector` in its public
        # members, so the plain-capacity container is a public requirement too.
        libutility
        # boost-ext/sml (v1.2.0), via the wrapper component in
        # `components/sml` that exposes the `third_party/sml` submodule. The
        # state machines live in this component, so its consumers do not name
        # `sml` themselves.
        sml
    PRIV_REQUIRES
        # `board.hpp` and `interrupt_handle.cpp` call the GPIO API; see the
        # target choice above.
        ${GPIO_DEPENDENCY}
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    THERMO_FIRMWARE_VERSION="${thermo_firmware_version}"
)

# Headers are target sources so a CMake file-API client (CLion) attaches them
# to this target; CMake adds no compile step for a header.
target_sources(${COMPONENT_LIB} PRIVATE
    "include/logic/application.hpp"
    "include/logic/board.hpp"
    "include/logic/configuration_data.hpp"
    "include/logic/configuration_validation.hpp"
    "include/logic/connection_policy.hpp"
    "include/logic/connectivity_test.hpp"
    "include/logic/firmware_version.hpp"
    "include/logic/interrupt_handle.hpp"
    "include/logic/led_manager.hpp"
    "include/logic/led_task.hpp"
    "include/logic/limits.hpp"
    "include/logic/measurement_uploader.hpp"
    "include/logic/mode.hpp"
    "include/logic/mode_selection.hpp"
    "include/logic/ntp_schedule.hpp"
    "include/logic/operational_data.hpp"
    "include/logic/ota_update.hpp"
    "include/logic/payload.hpp"
    "include/logic/pin_map.hpp"
    "include/logic/receiver_response.hpp"
    "include/logic/reboot.hpp"
    "include/logic/reset_gesture.hpp"
    "include/logic/rtc_data.hpp"
    "include/logic/self_signed_cert.hpp"
    "include/logic/sensor_configuration.hpp"
    "include/logic/sensor_sample.hpp"
    "include/logic/temp_format.hpp"
    "include/logic/web/configuration_page.hpp"
    "include/logic/web/configuration_submission.hpp"
    "include/logic/web/configuration_web.hpp"
    "include/logic/wifi_configuration.hpp"
)

# GCC's analyzer cannot model the writer task in `SequenceLock::read()` and
# reports its wait loop as infinite once the connectivity test instantiates it
# in this file. Disable that one category here; it stays fatal elsewhere.
set_source_files_properties(
    "src/web/configuration_web.cpp"
    PROPERTIES COMPILE_OPTIONS "-Wno-analyzer-infinite-loop")
