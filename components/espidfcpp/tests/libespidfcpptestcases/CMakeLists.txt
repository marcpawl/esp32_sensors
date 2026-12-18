# WHOLE_ARCHIVE keeps the TEST_CASE registrations in each consolidated driver
# even though neither runner names a case symbol.
#
# The socket-driven HTTP cases and the esp_timer fake cannot link on the chip:
# they use POSIX loopback and replace the real timer API. They are therefore
# appended only for the linux target.
#
# The GPIO cases need `esp_driver_gpio` on chip. On linux `hal_stub` supplies the
# mirrored declarations and a software model of ISR registration; `freertos` is
# available on both targets.
#
# The WiFi cases need the real driver on chip and the mirrored driver in
# `hal_stub` on linux, so they are appended only for the host target.
#
# The chip-temperature wrapper uses the real sensor driver on chip and the
# `hal_stub` software driver model on linux. Only the host cases control the
# reading; the on-target case checks that the real sensor reports a plausible
# value, unless the station MAC identifies the Wokwi simulator. `esp_hw_support`
# supplies `esp_mac.h` for that check.

set(test_srcs
    "src/test_http_server_types.cpp"
    "src/test_ds18b20.cpp"
    "src/test_interrupt_handle.cpp"
    "src/test_led.cpp"
    "src/test_mutex.cpp"
    "src/test_nvs.cpp"
    "src/test_one_message_queue.cpp"
    "src/test_power_gpio.cpp"
    "src/test_ring_buffer.cpp"
    "src/test_switch.cpp"
    "src/test_task.cpp"
    "src/test_wifi_types.cpp"
)

if(IDF_TARGET STREQUAL "linux")
    list(APPEND test_srcs
        "src/test_chip_temperature.cpp"
        "src/test_deep_sleep.cpp"
        "src/test_http_client.cpp"
        "src/test_http_server.cpp"
        "src/test_ntp_client.cpp"
        "src/test_timer.cpp"
        "src/fake_esp_timer.cpp"
        "src/test_wifi.cpp"
        "src/test_wifi_radio_assert_host.cpp"
    )
    set(GPIO_DEPENDENCY hal_stub)
else()
    set(GPIO_DEPENDENCY esp_driver_gpio)
    list(APPEND test_srcs
        "src/test_chip_temperature_board.cpp"
        "src/test_wifi_live.cpp"
    )
endif()

idf_component_register(
    SRCS ${test_srcs}
    INCLUDE_DIRS
        "src"
    PRIV_REQUIRES
        unity
	hwconfig
        libespidfcpp
        ${GPIO_DEPENDENCY}
        esp_hw_support
        freertos
        # The fork+exec abort harness (`assert_test_support.hpp`) and its
        # Unity-side helper are shared with the container cases.
        libutilitytestcases
    WHOLE_ARCHIVE
)

# Headers are target sources so a CMake file-API client (CLion) attaches them
# to this target; CMake adds no compile step for a header.
target_sources(${COMPONENT_LIB} PRIVATE
    "src/deep_sleep_assert_cases.hpp"
    "src/fake_esp_timer.hpp"
    "src/wifi_radio_assert_cases.hpp"
)

# GCC's analyzer cannot model how std::optional initialises its payload from
# Lock's move constructor, and reports a use of an uninitialized value while
# inlining Lock::try_lock() in test_mutex.cpp. The wrapper's move is correct
# (it exchanges the mutex pointer and the moved-from Lock is empty), so
# disable that one category for this file only; it stays fatal everywhere else.
set_source_files_properties(
    "src/test_mutex.cpp"
    PROPERTIES COMPILE_OPTIONS "-Wno-analyzer-use-of-uninitialized-value")

if(IDF_TARGET STREQUAL "linux")
    # GCC's static analyzer emits a locationless uninitialized-value diagnostic
    # from the std::string concatenations in test_http_server.cpp. A diagnostic
    # pragma cannot scope a locationless diagnostic, so disable that one
    # category for this file only; it stays fatal in the rest of the suite.
    set_source_files_properties(
        "src/test_http_server.cpp"
        PROPERTIES COMPILE_OPTIONS "-Wno-analyzer-use-of-uninitialized-value")

    # The Unity cases fork+exec this program to verify that a teardown error
    # aborts, without aborting the runner itself. It is a plain host executable
    # (no IDF runtime), emitted beside the consolidated test ELF so the cases
    # can locate it via /proc/self/exe.
    add_executable(wifi_radio_assert "src/test_wifi_radio_assert.cpp")
    target_link_libraries(wifi_radio_assert PRIVATE
        idf::libespidfcpp
        idf::hal_stub
        idf::libutilitytestcases
    )
    target_include_directories(wifi_radio_assert PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/src"
    )
    set_target_properties(wifi_radio_assert PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    )
    # Plain executables are outside the project's component flag loops, so
    # configure them here. The sanitizer helpers also put both runtimes on each
    # link line, because the programs link instrumented components.
    thermo_enable_gcc_analyzer(wifi_radio_assert)
    thermo_enable_compiler_warnings(wifi_radio_assert)
    thermo_enable_ubsan(wifi_radio_assert)
    thermo_enable_asan(wifi_radio_assert)

    # The Unity cases fork+exec this program to verify deep_sleep's linux
    # simulation (sleep then exit 0) and its abort cases, without terminating
    # the runner itself.
    add_executable(deep_sleep_assert "src/test_deep_sleep_assert.cpp")
    target_link_libraries(deep_sleep_assert PRIVATE
        idf::libespidfcpp
        idf::hal_stub
        idf::libutilitytestcases
    )
    target_include_directories(deep_sleep_assert PRIVATE
        "${CMAKE_CURRENT_LIST_DIR}/src"
    )
    set_target_properties(deep_sleep_assert PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    )
    thermo_enable_gcc_analyzer(deep_sleep_assert)
    thermo_enable_compiler_warnings(deep_sleep_assert)
    thermo_enable_ubsan(deep_sleep_assert)
    thermo_enable_asan(deep_sleep_assert)
endif()
