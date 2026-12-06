// On-target and host tests for `espidfcpp::Led` and `SoftLed`.
//
// The LED wrapper configures and drives a GPIO output on both targets: the chip
// uses the real driver, `linux` uses the GPIO mock in `hal_stub`. `SoftLed`
// wraps an existing `Led` and adds a software read-back of its pin, so a case
// can observe what `Led::write()` did. Two independently wired LEDs are used
// to show that a write to one pin leaves the other alone.

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/gpio.h"
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>

#include "espidfcpp/gpio.hpp"
#include "espidfcpp/led.hpp"
#include "espidfcpp/softled.hpp"
#include "hal/pin_map.hpp"
#include "unity.h"

namespace {

using thermo::espidfcpp::Gpio;
using thermo::espidfcpp::Led;
using thermo::espidfcpp::LedState;
using thermo::espidfcpp::SoftLed;

// The unit-test pins are named once in the shared pin map. They are spare,
// output-capable pins that are never part of the physical wiring, so driving
// them cannot disturb the board or the USB-Serial/JTAG console.
constexpr gpio_num_t kFirstPinNumber =
    static_cast<gpio_num_t>(thermo::pins::test::kSoftLed1.as_int());
constexpr gpio_num_t kSecondPinNumber =
    static_cast<gpio_num_t>(thermo::pins::test::kSoftLed2.as_int());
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

TEST_CASE("espidfcpp Led: construction configures the pin off",
          "[espidfcpp_led]")
{
    const Led led{kFirstPin};
    expect_level(led.gpio(), 0U);
    reset_pin(led.gpio());
}

TEST_CASE("espidfcpp Led: write drives the pin high and low", "[espidfcpp_led]")
{
    Led led = Led::create(kFirstPin);
    led.write(LedState::kOn);
    expect_level(kFirstPin, 1U);

    led.write(LedState::kOff);
    expect_level(kFirstPin, 0U);
    reset_pin(kFirstPin);
}

TEST_CASE("espidfcpp Led: last write wins", "[espidfcpp_led]")
{
    Led led = Led::create(kFirstPin);
    led.write(LedState::kOn);
    led.write(LedState::kOff);
    led.write(LedState::kOn);
    expect_level(kFirstPin, 1U);
    reset_pin(kFirstPin);
}

TEST_CASE("espidfcpp SoftLed: delegates to its Led", "[espidfcpp_led]")
{
    Led led = Led::create(kFirstPin);
    SoftLed soft_led{led};
    TEST_ASSERT_TRUE(soft_led.gpio() == led.gpio());
    expect_level(kFirstPin, 0U);

    soft_led.write(LedState::kOn);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(LedState::kOn),
                          static_cast<int>(soft_led.read()));

    led.write(LedState::kOff);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(LedState::kOff),
                          static_cast<int>(soft_led.read()));
    reset_pin(kFirstPin);
}

TEST_CASE("espidfcpp Led: two LEDs do not interfere", "[espidfcpp_led]")
{
    Led first = Led::create(kFirstPin);
    Led second = Led::create(kSecondPin);
    expect_level(kFirstPin, 0U);
    expect_level(kSecondPin, 0U);

    first.write(LedState::kOn);
    expect_level(kFirstPin, 1U);
    expect_level(kSecondPin, 0U);

    second.write(LedState::kOn);
    expect_level(kFirstPin, 1U);
    expect_level(kSecondPin, 1U);

    first.write(LedState::kOff);
    expect_level(kFirstPin, 0U);
    expect_level(kSecondPin, 1U);

    second.write(LedState::kOff);
    expect_level(kFirstPin, 0U);
    expect_level(kSecondPin, 0U);
    reset_pin(kFirstPin);
    reset_pin(kSecondPin);
}
