# `hwconfig` is header-only. The pin map uses ESP-IDF's `GPIO_NUM_*`
# constants, so `hwconfig.hpp` includes `driver/gpio.h`. On the chip that needs
# `esp_driver_gpio`; on `linux` that component is empty, so the mirrored header
# comes from `hal_stub`. The GPIO dependency is public because every consumer
# compiles that include through the header. Apart from that one header the
# component stays free of ESP-IDF and of every other repository component, so
# the firmware, the simulator, and the host suites can share one compile-time
# configuration.

if(IDF_TARGET STREQUAL "linux")
    set(GPIO_DEPENDENCY hal_stub)
else()
    set(GPIO_DEPENDENCY esp_driver_gpio)
endif()

idf_component_register(
    INCLUDE_DIRS
        "include"
    REQUIRES
        ${GPIO_DEPENDENCY}
)

# Headers are target sources so a CMake file-API client (CLion) attaches them
# to this target; CMake adds no compile step for a header.
target_sources(${COMPONENT_LIB} PRIVATE
    "include/hwconfig/hwconfig.hpp"
)
