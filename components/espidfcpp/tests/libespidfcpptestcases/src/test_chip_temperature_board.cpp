// On-target case: the real internal temperature sensor returns a plausible
// die temperature.
//
// Chip-only: the host uses the `hal_stub` driver model in
// test_chip_temperature.cpp, which has no hardware to read.
#include "espidfcpp/chip_temperature.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include "unity.h"

TEST_CASE("espidfcpp ChipTemperature: the real sensor reads a die temperature",
          "[espidfcpp_chip_temperature]")
{
    thermo::espidfcpp::ChipTemperature sensor;
    TEST_ASSERT_EQUAL(ESP_OK, sensor.init());

    auto const reading = sensor.read();
    TEST_ASSERT_TRUE(reading.has_value());

    // The sensor's accuracy is a few degrees near room temperature. This
    // window only catches a wildly wrong sample or a conversion in the wrong
    // unit, not a small error.
    TEST_ASSERT_GREATER_OR_EQUAL_INT(-4000, reading.value().raw());
    TEST_ASSERT_LESS_OR_EQUAL_INT(12500, reading.value().raw());
}
