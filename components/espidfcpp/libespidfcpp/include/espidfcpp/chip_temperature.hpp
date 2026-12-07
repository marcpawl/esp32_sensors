// ESP-IDF wrapper: the ESP32's on-die temperature sensor (§2.1, §10).
//
// Backed by the internal temperature-sensor driver (`esp_driver_tsens`):
// `init()` installs and enables the sensor, `read()` returns the die
// temperature. This is the silicon's temperature, which runs warmer than
// ambient, not an ambient sensor.
//
// `read()` reports a driver failure with `std::expected`, so a failed sample is
// never mistaken for a temperature of 0 °C.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <expected>

#include "utility/temperature.hpp"

namespace thermo::espidfcpp {

class ChipTemperature {
  public:
    ChipTemperature() noexcept;

    ChipTemperature(ChipTemperature const&) = delete;
    // Non-movable: `sensor_` owns the installed driver handle, so a defaulted
    // move would copy the pointer and let both destructors uninstall it.
    ChipTemperature(ChipTemperature&&) = delete;
    ~ChipTemperature() noexcept;
    ChipTemperature& operator=(ChipTemperature const&) = delete;
    ChipTemperature& operator=(ChipTemperature&&) = delete;

    // Installs and enables the internal temperature sensor. Must be called
    // before read().
    [[nodiscard]] esp_err_t init() noexcept;

    // Returns the die temperature tagged with its hundredths-of-a-degree
    // scale, or the driver error that prevented the read.
    [[nodiscard]] std::expected<utility::CentiCelsius, esp_err_t>
    read() noexcept;

  private:
    // Opaque handle for the installed ESP-IDF temperature sensor; null until
    // init() succeeds. Kept as `void*` so this header does not pull in the
    // driver's C headers (they are included only in the .cpp).
    void* sensor_ = nullptr;
};

}  // namespace thermo::espidfcpp
