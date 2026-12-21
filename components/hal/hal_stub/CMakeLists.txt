# `hal_stub` supplies the host implementations of the ESP-IDF APIs this
# repository wraps; chip builds link the real ESP-IDF drivers instead.
#
# Deep sleep (§3.8) needs no ESP-IDF dependency here: the stub implements it
# entirely in software.
#
# `gpio_stub.cpp` models the GPIO ISR API for the `linux` target, where
# `esp_driver_gpio` registers an empty component. It lets the shared
# `InterruptHandle` cases run on the host with the same source they use on the
# chip. This component also supplies the mirrored `driver/gpio.h`.
#
# `ds18b20_stub.cpp` and `onewire_bus.cpp` add simulated DS18B20 sensors on an
# open-drain GPIO pin, with `include/esp_rom_sys.h` redirecting the driver's
# `esp_rom_delay_us()` into virtual time so the bit-banged slots are decoded
# deterministically.
#
# `temperature_sensor_stub.cpp` plays the same role for the internal
# temperature sensor, which is also empty on `linux`. Its mirrored
# `driver/temperature_sensor.h` exists because the real header includes SoC-only
# headers, so the stub also models the driver's single-install state machine.
#
# `ota_stub.cpp` plays the same role for the HTTPS OTA calls, whose ESP-IDF
# components are empty on `linux`. The real headers are usable on the host, so
# no headers are mirrored; their components are excluded from the narrowed
# component set, so their include directories are added explicitly below.
#
# `wifi_driver_stub.cpp` plays the same role for the WiFi driver, which is also
# empty on `linux`. It supplies the mirrored `esp_wifi.h` and
# `esp_wifi_default.h` so ESP-IDF wrappers keep their normal include spelling.
# The opt-in hwsim project sets `THERMO_WIFI_BACKEND=HWSIM` and omits this one
# source, so `hal_hwsim` can define the same C API without a duplicate symbol.

if(THERMO_WIFI_BACKEND STREQUAL "HWSIM")
    set(WIFI_DRIVER_SOURCE "")
else()
    set(WIFI_DRIVER_SOURCE "wifi_driver_stub.cpp")
endif()

idf_component_register(
    SRCS
        "ds18b20_stub.cpp"
        "esp_timer_stub.cpp"
        "gpio_stub.cpp"
        "ntp_stub.cpp"
        "onewire_bus.cpp"
        "ota_stub.cpp"
        "temperature_sensor_stub.cpp"
        ${WIFI_DRIVER_SOURCE}
        "deep_sleep_stub.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
        # The real HTTPS OTA headers include headers from these components.
        # They are public so any consumer including the real OTA headers
        # through `hal_stub` sees the transitive include paths.
        esp_http_client
        esp_event
        esp_partition
        esp_app_format
    # `esp_timer_stub.cpp` implements the `esp_timer` C API for the host; the
    # IDF component supplies only the headers on `linux`, and `esp_etm.h` (via
    # `esp_timer.h`) comes from `esp_hw_support`. FreeRTOS provides the
    # software timers the stub is built on.
    PRIV_REQUIRES
        esp_timer
        esp_hw_support
        esp_netif
        freertos
)

# `esp_https_ota`, `app_update`, `bootloader_support`, and
# `esp_bootloader_format` return before registering on `linux`, and the
# narrowed `COMPONENTS` lists exclude them, so they cannot be required or
# queried by component name. Point at their include directories directly so
# `ota_stub.cpp` and `libespidfcpp`'s `ota.cpp` keep the ESP-IDF include
# spelling. `libespidfcpp` inherits them through its `hal_stub` requirement.
idf_build_get_property(idf_path IDF_PATH)
target_include_directories(${COMPONENT_LIB} PUBLIC
    "${idf_path}/components/esp_https_ota/include"
    "${idf_path}/components/app_update/include"
    "${idf_path}/components/bootloader_support/include"
    "${idf_path}/components/esp_bootloader_format/include"
    "${idf_path}/components/esp_app_format/include"
)

# Headers are target sources so a CMake file-API client (CLion) attaches them
# to this target; CMake adds no compile step for a header.
target_sources(${COMPONENT_LIB} PRIVATE
    "include/driver/gpio.h"
    "include/driver/temperature_sensor.h"
    "include/esp_rom_sys.h"
    "include/esp_sleep.h"
    "include/esp_sntp.h"
    "include/esp_wifi.h"
    "include/esp_wifi_default.h"
    "include/hal_stub/ds18b20_stub.hpp"
    "include/hal_stub/esp_wifi_stub.hpp"
    "include/hal_stub/ntp_stub.hpp"
    "include/hal_stub/ota_stub.hpp"
    "include/hal_stub/temperature_sensor_stub.hpp"
)
