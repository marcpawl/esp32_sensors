# `unity` supplies the runner; `esp_partition` and `nvs_flash` are the
# subject under test, including the private linux flash-file control struct.
idf_component_register(
    SRCS
        "test_main.cpp"
    INCLUDE_DIRS
        "."
    PRIV_REQUIRES
        esp_partition
        nvs_flash
        unity
)

# The suite bootstraps its own emulated flash image. Pinning the generated
# partition table at configure time keeps the test independent of the
# working directory it is launched from.
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    "ESP_IDF_STABILITY_PARTITION_TABLE=\"${CMAKE_BINARY_DIR}/partition_table/partition-table.bin\"")
