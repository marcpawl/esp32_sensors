# ESP-IDF requires the component that defines `app_main` to be named `main`.
#
# The sources are donny's, reused by relative path so the stub and HWSIM
# variants cannot drift apart. Only the flash-image definitions differ:
# this project's own build directory and its own flash file name.

idf_component_register(
    SRCS
        "../../donny/main/main.cpp"
        "../../donny/main/flash_image.cpp"
    INCLUDE_DIRS
        "../../donny/main"
    REQUIRES
        hal_stub
        hal_hwsim
        libespidfcpp
        liblogic
        libsimulator
        json
    PRIV_REQUIRES
        esp_partition
)

# Headers are target sources so a CMake file-API client (CLion) attaches them
# to this target; CMake adds no compile step for a header.
target_sources(${COMPONENT_LIB} PRIVATE
    "../../donny/main/flash_image.hpp"
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    "DONNY_FLASH_FILE=\"${CMAKE_BINARY_DIR}/donny_hwsim_flash.bin\""
    "DONNY_PARTITION_TABLE=\"${CMAKE_BINARY_DIR}/partition_table/partition-table.bin\"")
