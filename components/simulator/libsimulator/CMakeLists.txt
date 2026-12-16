# `libsimulator` — host-side simulator support.
#
# It targets ESP-IDF's `linux` target only: the simulator emulates hardware, so
# it must never be built into the firmware for the chip. `mcgowan` does not put
# this grouping directory on its component search path, and the guard below
# turns an accidental link into a configure-time error instead of a surprise
# later.
#
# `liblogic` is public because `simulator/board_simulator.hpp` derives from
# `logic::Board`. `libespidfcpp` is public because
# `simulator/console_task.hpp` derives from `espidfcpp::Task`. `libutility` is
# public because `simulator/console_protocol.hpp` exposes its fixed-capacity
# string. `hal_stub` is private because the console protocol drives its
# simulated DS18B20 sensors directly.
if(NOT IDF_TARGET STREQUAL "linux")
    message(FATAL_ERROR
        "libsimulator targets the ESP-IDF 'linux' target only "
        "(IDF_TARGET is '${IDF_TARGET}').\n"
        "It must never be required by a chip-target project.")
endif()

idf_component_register(
    SRCS
        "src/console_apply.cpp"
        "src/console_parse.cpp"
        "src/console_protocol.cpp"
        "src/console_render.cpp"
        "src/console_task.cpp"
        "src/restore_hardware.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        libespidfcpp
        liblogic
        libutility
    PRIV_REQUIRES
        hal_stub
)

# Headers are target sources so a CMake file-API client (CLion) attaches them
# to this target; CMake adds no compile step for a header.
target_sources(${COMPONENT_LIB} PRIVATE
    "include/simulator/board_simulator.hpp"
    "include/simulator/console_protocol.hpp"
    "include/simulator/console_task.hpp"
    "include/simulator/restore_hardware.hpp"
    "include/simulator/volatile_rtc_data_store.hpp"
)
