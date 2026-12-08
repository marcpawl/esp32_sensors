// Host tests for `espidfcpp::ChipTemperature`.
//
// The wrapper drives the internal temperature sensor through the ESP-IDF
// driver. On `linux` that driver is empty, so `hal_stub` supplies a software
// model and these cases set the reported temperature through its test-only
// hooks. The model follows the real driver's single-install state machine.
//
// The important contract here is that a failed read is reported out of band as
// `std::unexpected`, never as an in-band temperature of 0 °C.
#include "espidfcpp/chip_temperature.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <concepts>
#include <cstdint>
#include <expected>

#include "hal_stub/temperature_sensor_stub.hpp"
#include "unity.h"
#include "utility/temperature.hpp"

namespace {

using thermo::espidfcpp::ChipTemperature;
using thermo::utility::CentiCelsius;

// The wrapper's interface: default-constructible, deliberately non-movable so
// one object owns the installed handle, with an `init()` status and a
// `read()` that reports the sensor error out of band.
template<typename T>
concept ChipTemperatureApi =
    std::default_initializable<T> && !std::move_constructible<T> &&
    requires(T sensor) {
        { sensor.init() } -> std::same_as<esp_err_t>;
        {
            sensor.read()
        } -> std::same_as<std::expected<CentiCelsius, esp_err_t>>;
    };

// Starts each case from a fresh driver: forget any sensor a failing case left
// installed, then install and enable one.
void init_sensor(ChipTemperature& sensor)
{
    thermo::hal::stub::temperature_sensor_stub_reset();
    TEST_ASSERT_EQUAL(ESP_OK, sensor.init());
}

void expect_reading(ChipTemperature& sensor, std::int16_t expected)
{
    auto const reading = sensor.read();
    TEST_ASSERT_TRUE(reading.has_value());
    TEST_ASSERT_EQUAL_INT16(expected, reading.value().raw());
}

}  // namespace

TEST_CASE("espidfcpp ChipTemperature: exposes init() and an expected read()",
          "[espidfcpp_chip_temperature]")
{
    static_assert(ChipTemperatureApi<ChipTemperature>);
}

TEST_CASE("espidfcpp ChipTemperature: init() installs the sensor once",
          "[espidfcpp_chip_temperature]")
{
    ChipTemperature sensor;
    init_sensor(sensor);

    // The driver allows one installed sensor, so a second install fails
    // instead of replacing it.
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, sensor.init());
}

TEST_CASE("espidfcpp ChipTemperature: defaults to a plausible room temperature",
          "[espidfcpp_chip_temperature]")
{
    ChipTemperature sensor;
    init_sensor(sensor);
    expect_reading(sensor, 2500);
}

TEST_CASE("espidfcpp ChipTemperature: read() reflects the sensor temperature",
          "[espidfcpp_chip_temperature]")
{
    ChipTemperature sensor;
    init_sensor(sensor);

    thermo::hal::stub::temperature_sensor_stub_set_celsius(23.50f);
    expect_reading(sensor, 2350);

    thermo::hal::stub::temperature_sensor_stub_set_celsius(-5.00f);
    expect_reading(sensor, -500);
}

TEST_CASE("espidfcpp ChipTemperature: the last temperature set wins",
          "[espidfcpp_chip_temperature]")
{
    ChipTemperature sensor;
    init_sensor(sensor);

    thermo::hal::stub::temperature_sensor_stub_set_celsius(10.00f);
    thermo::hal::stub::temperature_sensor_stub_set_celsius(40.00f);
    thermo::hal::stub::temperature_sensor_stub_set_celsius(30.50f);
    expect_reading(sensor, 3050);
}

TEST_CASE("espidfcpp ChipTemperature: 0.00 °C is a valid reading",
          "[espidfcpp_chip_temperature]")
{
    ChipTemperature sensor;
    init_sensor(sensor);

    thermo::hal::stub::temperature_sensor_stub_set_celsius(0.0f);
    expect_reading(sensor, 0);
}

TEST_CASE("espidfcpp ChipTemperature: read() reports a driver failure",
          "[espidfcpp_chip_temperature]")
{
    ChipTemperature sensor;
    init_sensor(sensor);

    thermo::hal::stub::temperature_sensor_stub_set_read_error(ESP_FAIL);
    auto const reading = sensor.read();
    TEST_ASSERT_FALSE(reading.has_value());
    TEST_ASSERT_EQUAL(ESP_FAIL, reading.error());
}
