// ESP-IDF wrapper: the ESP32's on-die temperature sensor (§2.1, §10).
//
// Install the driver in init(), then read the die temperature in hundredths of
// a degree Celsius. A driver error is returned from read(), never mapped to a
// temperature value.
#include "espidfcpp/chip_temperature.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/temperature_sensor.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cassert>
#include <cmath>
#include <expected>

#include "utility/temperature.hpp"

namespace thermo::espidfcpp {
namespace {

// The internal sensor is usable roughly over -10..80 °C on most ESP32 parts;
// a slightly wider window avoids "boundary cannot meet the range" warnings
// while covering the silicon's real operating range.
constexpr int kRangeMinC = -10;
constexpr int kRangeMaxC = 80;

// Converts a float Celsius reading to hundredths, rounded to nearest.
[[nodiscard]] utility::CentiCelsius to_x100(float celsius) noexcept
{
    return utility::CentiCelsius{
        static_cast<std::int16_t>(std::lround(celsius * 100.0f))};
}

}  // namespace

ChipTemperature::ChipTemperature() noexcept = default;

ChipTemperature::~ChipTemperature() noexcept
{
    if (sensor_ != nullptr) {
        temperature_sensor_disable(
            static_cast<temperature_sensor_handle_t>(sensor_));
        temperature_sensor_uninstall(
            static_cast<temperature_sensor_handle_t>(sensor_));
        sensor_ = nullptr;
    }
}

esp_err_t ChipTemperature::init() noexcept
{
    temperature_sensor_config_t cfg =
        TEMPERATURE_SENSOR_CONFIG_DEFAULT(kRangeMinC, kRangeMaxC);

    temperature_sensor_handle_t handle = nullptr;
    esp_err_t err = temperature_sensor_install(&cfg, &handle);
    if (err != ESP_OK) {
        return err;
    }
    sensor_ = handle;

    err = temperature_sensor_enable(handle);
    if (err != ESP_OK) {
        temperature_sensor_uninstall(handle);
        sensor_ = nullptr;
        return err;
    }
    return ESP_OK;
}

std::expected<utility::CentiCelsius, esp_err_t> ChipTemperature::read() noexcept
{
    assert(sensor_ != nullptr &&
           "ChipTemperature::init() must be called before read()");

    float celsius = 0.0f;
    esp_err_t err = temperature_sensor_get_celsius(
        static_cast<temperature_sensor_handle_t>(sensor_), &celsius);
    if (err != ESP_OK) {
        return std::unexpected(err);
    }
    return to_x100(celsius);
}

}  // namespace thermo::espidfcpp
