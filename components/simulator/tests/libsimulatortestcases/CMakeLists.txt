# `libsimulatortestcases` is host-only: it requires `libsimulator`, which
# emulates hardware and fails at configure time on a chip target. The chip
# driver must not put `components/simulator/tests` on its component search
# path.
#
# WHOLE_ARCHIVE keeps the TEST_CASE registrations in the consolidated host
# driver even though its runner never names a case symbol.

if(NOT IDF_TARGET STREQUAL "linux")
    message(FATAL_ERROR
        "libsimulatortestcases targets the ESP-IDF 'linux' target only "
        "(IDF_TARGET is '${IDF_TARGET}').\n"
        "It must never be required by a chip-target project.")
endif()

idf_component_register(
    SRCS
        "test_console_protocol.cpp"
        "test_console_task.cpp"
        "test_ds18b20_bus.cpp"
        "test_restore_hardware.cpp"
        "test_volatile_rtc_data_store.cpp"
    INCLUDE_DIRS
        "."
    REQUIRES
        libsimulator
    PRIV_REQUIRES
        libespidfcpp
        liblogic
        hal_stub
        unity
    WHOLE_ARCHIVE
)
