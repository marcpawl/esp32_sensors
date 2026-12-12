# `hwconfig` is header-only and sits below the HAL layer: it must stay
# free of ESP-IDF and of every other repository component so the firmware, the
# simulator, and the host suites can share one compile-time configuration.

idf_component_register(
    INCLUDE_DIRS
        "include"
)

# Headers are target sources so a CMake file-API client (CLion) attaches them
# to this target; CMake adds no compile step for a header.
target_sources(${COMPONENT_LIB} PRIVATE
    "include/hwconfig/hwconfig.hpp"
)
