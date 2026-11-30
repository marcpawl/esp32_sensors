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

set(test_srcs
    "src/test_http_server_types.cpp"
    "src/test_interrupt_handle.cpp"
    "src/test_led.cpp"
    "src/test_mutex.cpp"
    "src/test_nvs.cpp"
    "src/test_one_message_queue.cpp"
    "src/test_ring_buffer.cpp"
    "src/test_switch.cpp"
    "src/test_task.cpp"
)

if(IDF_TARGET STREQUAL "linux")
    list(APPEND test_srcs
        "src/test_http_server.cpp"
        "src/test_timer.cpp"
        "src/fake_esp_timer.cpp"
        "src/test_wifi.cpp"
    )
    set(GPIO_DEPENDENCY hal_stub)
else()
    set(GPIO_DEPENDENCY esp_driver_gpio)
endif()

idf_component_register(
    SRCS ${test_srcs}
    INCLUDE_DIRS
        "src"
    PRIV_REQUIRES
        unity
        libespidfcpp
        ${GPIO_DEPENDENCY}
        freertos
    WHOLE_ARCHIVE
)

# Headers are target sources so a CMake file-API client (CLion) attaches them
# to this target; CMake adds no compile step for a header.
target_sources(${COMPONENT_LIB} PRIVATE "src/fake_esp_timer.hpp")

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
endif()
