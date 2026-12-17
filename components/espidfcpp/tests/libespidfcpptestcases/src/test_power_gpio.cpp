// On-target and host tests for `espidfcpp::PowerGpio` and `SoftPowerGpio`.
//
// The power wrapper configures and drives a GPIO output on both targets: the
// chip uses the real driver, `linux` uses the GPIO mock in `hal_stub`.
// `SoftPowerGpio` wraps an existing `PowerGpio` and adds a software read-back
// of its pin, so a case can observe what `on()`/`off()` did. Two independently
// wired outputs are used to show that a write to one pin leaves the other
// alone.

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/gpio.h"
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>

#include "espidfcpp/gpio.hpp"
#include "espidfcpp/power_gpio.hpp"
#include "espidfcpp/soft_power_gpio.hpp"
#include "hwconfig/hwconfig.hpp"
#include "unity.h"

namespace {

using thermo::espidfcpp::Gpio;
using thermo::espidfcpp::PowerGpio;
using thermo::espidfcpp::PowerState;
using thermo::espidfcpp::SoftPowerGpio;

// The unit-test pins are named once in the shared pin map. They are spare,
// output-capable pins that are never part of the physical wiring, so driving
// them cannot disturb the board or the USB-Serial/JTAG console.
constexpr gpio_num_t kFirstPinNumber = thermo::hardware_config::kSoftPower;
constexpr gpio_num_t kSecondPinNumber = thermo::hardware_config::kSoftDs18b20;
constexpr Gpio kFirstPin{kFirstPinNumber};
constexpr Gpio kSecondPin{kSecondPinNumber};

void expect_level(Gpio gpio, std::uint32_t expected) noexcept
{
    TEST_ASSERT_EQUAL_UINT32(
        expected,
        static_cast<std::uint32_t>(gpio_get_level(gpio.as_gpio_num_t())));
}

void reset_pin(Gpio gpio) noexcept
{
    TEST_ASSERT_EQUAL(ESP_OK, gpio_reset_pin(gpio.as_gpio_num_t()));
}

}  // namespace

TEST_CASE("espidfcpp PowerGpio: construction configures the pin off",
          "[espidfcpp_power_gpio]")
{
    const PowerGpio power{kFirstPin};
    expect_level(power.gpio(), 0U);
    reset_pin(power.gpio());
}

TEST_CASE("espidfcpp PowerGpio: on and off drive the pin high and low",
          "[espidfcpp_power_gpio]")
{
    PowerGpio power{kFirstPin};
    power.on();
    expect_level(kFirstPin, 1U);

    power.off();
    expect_level(kFirstPin, 0U);
    reset_pin(kFirstPin);
}

TEST_CASE("espidfcpp PowerGpio: last write wins", "[espidfcpp_power_gpio]")
{
    PowerGpio power{kFirstPin};
    power.on();
    power.off();
    power.on();
    expect_level(kFirstPin, 1U);
    reset_pin(kFirstPin);
}

TEST_CASE("espidfcpp SoftPowerGpio: delegates to its PowerGpio",
          "[espidfcpp_power_gpio]")
{
    PowerGpio power{kFirstPin};
    SoftPowerGpio soft_power{power};
    TEST_ASSERT_TRUE(soft_power.gpio() == power.gpio());
    TEST_ASSERT_EQUAL_INT(static_cast<int>(PowerState::kOff),
                          static_cast<int>(soft_power.read()));

    soft_power.on();
    TEST_ASSERT_EQUAL_INT(static_cast<int>(PowerState::kOn),
                          static_cast<int>(soft_power.read()));

    soft_power.off();
    TEST_ASSERT_EQUAL_INT(static_cast<int>(PowerState::kOff),
                          static_cast<int>(soft_power.read()));

    power.on();
    TEST_ASSERT_EQUAL_INT(static_cast<int>(PowerState::kOn),
                          static_cast<int>(soft_power.read()));

    power.off();
    TEST_ASSERT_EQUAL_INT(static_cast<int>(PowerState::kOff),
                          static_cast<int>(soft_power.read()));
    reset_pin(kFirstPin);
}

TEST_CASE("espidfcpp PowerGpio: two outputs do not interfere",
          "[espidfcpp_power_gpio]")
{
    PowerGpio first{kFirstPin};
    PowerGpio second{kSecondPin};
    expect_level(kFirstPin, 0U);
    expect_level(kSecondPin, 0U);

    first.on();
    expect_level(kFirstPin, 1U);
    expect_level(kSecondPin, 0U);

    second.on();
    expect_level(kFirstPin, 1U);
    expect_level(kSecondPin, 1U);

    first.off();
    expect_level(kFirstPin, 0U);
    expect_level(kSecondPin, 1U);

    second.off();
    expect_level(kFirstPin, 0U);
    expect_level(kSecondPin, 0U);
    reset_pin(kFirstPin);
    reset_pin(kSecondPin);
}
