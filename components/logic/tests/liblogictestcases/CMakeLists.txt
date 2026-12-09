# WHOLE_ARCHIVE keeps the TEST_CASE registrations in each consolidated driver
# even though neither runner names a case symbol.
#
# The reboot case relies on the linux shutdown handler to escape esp_restart(),
# the LED-runner case needs the pin-free GPIO model from hal_stub, and the WiFi
# configuration cases need its fake WiFi driver. They are appended only for the
# host target; the remaining cases build for chip and host alike.
#
# The driver-free firmware sources are compiled directly from `mcgowan/src`
# rather than copied, so the cases exercise the production code.

set(test_srcs
    "test_temp_format.cpp"
    "test_payload.cpp"
    "test_build_json.cpp"
    "test_measurement_uploader.cpp"
    "test_receiver_response.cpp"
    "test_config_validation.cpp"
    "test_config_page.cpp"
    "test_configuration_data.cpp"
    "test/web/test_configuration_page.cpp"
    "test/web/test_configuration_submission.cpp"
    "test_configuration_validation.cpp"
    "test_connectivity_test.cpp"
    "test_rom_id.cpp"
    "test_rtc_buffer.cpp"
    "test_mode_selection.cpp"
    "test_operational_data.cpp"
    "test_reset_gesture.cpp"
)

if(IDF_TARGET STREQUAL "linux")
    list(APPEND test_srcs
        "test_led_runner.cpp"
        "test_reboot.cpp"
        "test_wifi_configuration.cpp"
    )
    set(HAL_DEPENDENCY hal_stub)
endif()

set(sut_srcs
    "${CMAKE_CURRENT_LIST_DIR}/../../../../mcgowan/src/app_config.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../../../../mcgowan/src/config_page.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../../../../mcgowan/src/power_source.cpp"
)

idf_component_register(
    SRCS ${test_srcs} ${sut_srcs}
    INCLUDE_DIRS
        "."
        "${CMAKE_CURRENT_LIST_DIR}/../../../../mcgowan/src/include"
    PRIV_REQUIRES
        unity
        libespidfcpp
        liblogic
        ${HAL_DEPENDENCY}
    WHOLE_ARCHIVE
)

# GCC's analyzer emits a locationless uninitialized-value diagnostic from the
# std::string concatenations in config_page.cpp on the host compiler. A
# diagnostic pragma cannot scope a locationless diagnostic, so disable that
# one category for this file only; it stays fatal in the rest of the suite.
set_source_files_properties(
    "${CMAKE_CURRENT_LIST_DIR}/../../../../mcgowan/src/config_page.cpp"
    PROPERTIES COMPILE_OPTIONS "-Wno-analyzer-use-of-uninitialized-value")
