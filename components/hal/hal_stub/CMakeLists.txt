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
        "temperature_sensor_stub.cpp"
        ${WIFI_DRIVER_SOURCE}
        "deep_sleep_stub.cpp"
    INCLUDE_DIRS
        "include"
    REQUIRES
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
    "include/hal_stub/temperature_sensor_stub.hpp"
)
