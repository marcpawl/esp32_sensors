// Test-only controls for the software model of the ESP-IDF temperature-sensor
// driver (`driver/temperature_sensor.h`).
//
// Host tests drive the model through these hooks instead of chip registers:
// `reset()` returns it to a fresh install, and the setters choose the reading
// or inject a driver failure. They have no ESP-IDF counterpart and exist only
// on `linux`.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop

// NOLINTEND

namespace thermo::hal::stub {

// Forgets any installed sensor, restores the default 25.0 °C reading, and
// clears an injected read failure.
void temperature_sensor_stub_reset() noexcept;

// Sets the value `temperature_sensor_get_celsius()` writes on success.
void temperature_sensor_stub_set_celsius(float celsius) noexcept;

// Makes `temperature_sensor_get_celsius()` return `error` instead of a
// reading; pass `ESP_OK` to clear it. The driver still reports argument and
// enabled-state errors first.
void temperature_sensor_stub_set_read_error(esp_err_t error) noexcept;

}  // namespace thermo::hal::stub
