# ESP-IDF requires the component that defines `app_main` to be named `main`,
# so the application sources live under `mcgowan/src/` and are compiled here.
#
# **Add new sources here** or they will not compile. Board-independent logic
# lives in the `liblogic` component instead.

set(mcgowan_src "${CMAKE_CURRENT_LIST_DIR}/../src")

idf_component_register(
    SRCS
        "${mcgowan_src}/main.cpp"
        "${mcgowan_src}/rtc_storage.cpp"
    REQUIRES
        liblogic
        libutility
        libespidfcpp
        nvs_flash
        esp_wifi
        esp_netif
        esp_event
        esp_https_server
        esp_http_client
        esp_adc
        esp_driver_gpio
        esp_driver_usb_serial_jtag
        esp_driver_uart
        esp_timer
        mbedtls
        lwip
)

# Headers are target sources so a CMake file-API client (CLion) attaches them
# to this target; CMake adds no compile step for a header.
target_sources(${COMPONENT_LIB} PRIVATE
    "${mcgowan_src}/rtc_storage.hpp"
)

