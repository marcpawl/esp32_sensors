# FreeRTOS and logging come from ESP-IDF's common requirements. `esp_http_server`
# is a public requirement because `http_server.hpp` includes `esp_http_server.h`;
# it is also available for the `linux` target.
#
# `esp_timer` is public because `timer.hpp` includes `esp_timer.h`, and
# `esp_hw_support` supplies `esp_etm.h`, which `esp_timer.h` includes on the
# `linux` target as well.
#
# `libutility` is public because `task.hpp`, `timer.hpp` and the HTTP
# vocabulary use `static_string` / `static_vector` from it.
#
# `esp_ringbuf` is public because `handle.hpp` and `ring_buffer.hpp` include
# `freertos/ringbuf.h`; the component is available for the `linux` target too.
#
# `nvs_flash` is public because `nvs.hpp` includes `nvs_flash.h` and
# `nvs.cpp` calls the flash initialization API.
#
# `gpio.hpp` includes the GPIO driver header. On the chip it needs
# `esp_driver_gpio`; on `linux` that component is empty, so the mock header
# and definitions come from `hal_stub`.
#
# `chip_temperature.cpp` includes the internal temperature-sensor driver header.
# On the chip it needs `esp_driver_tsens`; on `linux` that component is empty,
# so the mirrored header comes from `hal_stub`, which the GPIO dependency
# already requires.
#
# `wifi.cpp` calls the WiFi driver and the default WiFi netif API, and
# `wifi.hpp` names `esp_netif_t`, so `esp_netif` is a public requirement. On the
# chip the driver and netif come from `esp_wifi`, `esp_event` and `esp_netif`;
# on `linux` the real WiFi component is empty, so `hal_stub` mirrors the
# headers. Its software driver is the default; the opt-in `wifi_hwsim` project
# selects `hal_hwsim` instead with `THERMO_WIFI_BACKEND=HWSIM`.
#
# `ota.cpp` calls the ESP-IDF HTTPS OTA and app-update APIs. On the chip it
# needs `esp_https_ota` and `app_update`; on `linux` those components are
# empty, so `hal_stub` supplies the C calls and exposes their include
# directories.

set(ESPIDFCPP_SRCS
    "src/chip_temperature.cpp"
    "src/deep_sleep.cpp"
    "src/ds18b20.cpp"
    "src/http_client.cpp"
    "src/http_server.cpp"
    "src/interrupt_handle.cpp"
    "src/led.cpp"
    "src/mutex.cpp"
    "src/ntp_client.cpp"
    "src/nvs.cpp"
    "src/ota.cpp"
    "src/power_gpio.cpp"
    "src/switch.cpp"
    "src/task.cpp"
    "src/wifi.cpp"
)

if(IDF_TARGET STREQUAL "linux")
    # esp_wifi is empty on linux, so the WIFI_EVENT base needs one definition
    # that is not duplicated by a HAL backend.
    list(APPEND ESPIDFCPP_SRCS "src/wifi_event_linux.cpp")
    set(GPIO_DEPENDENCY hal_stub)
    # esp_driver_tsens is empty on linux; `hal_stub` supplies the mirror.
    set(TSENS_DEPENDENCY "")
    # SNTP lives in lwip, which the host does not build; `hal_stub` mirrors the
    # header and supplies the C calls.
    set(SNTP_DEPENDENCY "")
    if(THERMO_WIFI_BACKEND STREQUAL "HWSIM")
        set(WIFI_DEPENDENCY hal_hwsim)
    else()
        set(WIFI_DEPENDENCY hal_stub)
    endif()
    # esp_https_ota and app_update have no linux implementation; `hal_stub`
    # supplies the OTA C calls and exposes their real include directories.
    set(OTA_DEPENDENCIES "")
else()
    set(GPIO_DEPENDENCY esp_driver_gpio)
    set(TSENS_DEPENDENCY esp_driver_tsens)
    set(SNTP_DEPENDENCY lwip)
    set(WIFI_DEPENDENCY esp_wifi)
    set(OTA_DEPENDENCIES esp_https_ota app_update)
endif()

idf_component_register(
    SRCS
        ${ESPIDFCPP_SRCS}
    INCLUDE_DIRS
        "include"
    REQUIRES
        libutility
	hwconfig
        esp_http_server
        esp_ringbuf
        esp_timer
        esp_hw_support
	nvs_flash
        esp_netif
        ${GPIO_DEPENDENCY}
    PRIV_REQUIRES
        esp_event
        esp_http_client
        mbedtls
        ${SNTP_DEPENDENCY}
        ${WIFI_DEPENDENCY}
        ${TSENS_DEPENDENCY}
        ${OTA_DEPENDENCIES}
)

if(IDF_TARGET STREQUAL "linux")
    # hal_stub's mirrored esp_sleep.h must be found before ESP-IDF's header,
    # which includes a chip-only hal/gpio_types.h on this linux target.
    idf_component_get_property(hal_stub_dir hal_stub COMPONENT_DIR)
    target_include_directories(${COMPONENT_LIB} BEFORE PRIVATE "${hal_stub_dir}/include")
endif()

# Headers are target sources so a CMake file-API client (CLion) attaches them
# to this target; CMake adds no compile step for a header.
target_sources(${COMPONENT_LIB} PRIVATE
    "include/espidfcpp/chip_temperature.hpp"
    "include/espidfcpp/deep_sleep.hpp"
    "include/espidfcpp/detail/ds18b20_protocol.hpp"
    "include/espidfcpp/ds18b20.hpp"
    "include/espidfcpp/gpio.hpp"
    "include/espidfcpp/handle.hpp"
    "include/espidfcpp/http_client.hpp"
    "include/espidfcpp/http_server.hpp"
    "include/espidfcpp/http_server_types.hpp"
    "include/espidfcpp/interrupt_handle.hpp"
    "include/espidfcpp/led.hpp"
    "include/espidfcpp/mutex.hpp"
    "include/espidfcpp/ntp_client.hpp"
    "include/espidfcpp/nvs.hpp"
    "include/espidfcpp/one_message_queue.hpp"
    "include/espidfcpp/ota.hpp"
    "include/espidfcpp/power_gpio.hpp"
    "include/espidfcpp/ring_buffer.hpp"
    "include/espidfcpp/soft_power_gpio.hpp"
    "include/espidfcpp/softled.hpp"
    "include/espidfcpp/softswitch.hpp"
    "include/espidfcpp/switch.hpp"
    "include/espidfcpp/task.hpp"
    "include/espidfcpp/timer.hpp"
    "include/espidfcpp/wifi.hpp"
    "include/espidfcpp/wifi_types.hpp"
)
