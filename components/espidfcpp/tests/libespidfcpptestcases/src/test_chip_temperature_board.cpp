// On-target case: the real internal temperature sensor returns a plausible
// die temperature.
//
// Chip-only: the host uses the `hal_stub` driver model in
// test_chip_temperature.cpp, which has no hardware to read.
#include <array>
#include <cstdint>

#include "espidfcpp/chip_temperature.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#include "esp_mac.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include "unity.h"

namespace {

// Wokwi does not emulate the ESP32-S3 internal temperature sensor, so the
// driver reports an out-of-range reading there. `wokwi/diagram.json` gives
// the simulated board this locally administered MAC address; it is the only
// reason this case skips, so a real board still asserts the sensor reading.
constexpr std::array<std::uint8_t, 6> kWokwiBoardMac{0x02, 0x00, 0x00,
                                                     0x00, 0x00, 0x01};

}  // namespace

TEST_CASE("espidfcpp ChipTemperature: the real sensor reads a die temperature",
          "[espidfcpp_chip_temperature]")
{
    std::array<std::uint8_t, 6> mac{};
    TEST_ASSERT_EQUAL(ESP_OK, esp_read_mac(mac.data(), ESP_MAC_WIFI_STA));
    if (mac == kWokwiBoardMac) {
        TEST_IGNORE_MESSAGE(
            "Wokwi does not emulate the internal temperature sensor");
    }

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
