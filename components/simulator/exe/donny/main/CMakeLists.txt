# ESP-IDF requires the component that defines `app_main` to be named `main`.

idf_component_register(
    SRCS
        "main.cpp"
        "flash_image.cpp"
    INCLUDE_DIRS
        "."
    REQUIRES
        hal_stub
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
    "flash_image.hpp"
)

# The persistent image and the partition table it is created from live in the
# build tree. Fixing both paths at configure time lets donny.elf find them
# whatever directory it is launched from (the shell or the CLion run
# configuration).
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    "DONNY_FLASH_FILE=\"${CMAKE_BINARY_DIR}/donny_flash.bin\""
    "DONNY_PARTITION_TABLE=\"${CMAKE_BINARY_DIR}/partition_table/partition-table.bin\"")
