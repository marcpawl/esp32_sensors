// On-target and host tests for `espidfcpp::Led` and `SoftLed`.
//
// The LED wrapper drives a GPIO output on both targets: the chip uses the real
// driver, `linux` uses the GPIO mock in `hal_stub`. `SoftLed` adds only a
// software read-back of the pin, so a case can observe what `Led::write()`
// did. Two independently wired LEDs are used to show that a write to one pin
// leaves the other alone.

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
#include "unity.h"

namespace {

using thermo::espidfcpp::Gpio;
using thermo::espidfcpp::Led;
using thermo::espidfcpp::LedState;
using thermo::espidfcpp::SoftLed;

// Spare output-capable pins, clear of the board's assignments (1, 2, 4, 16,
// 17, 25, 34) and of the switch cases' pins (5, 18).
constexpr Gpio kFirstPin{GPIO_NUM_19};
constexpr Gpio kSecondPin{GPIO_NUM_20};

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

TEST_CASE("espidfcpp Led: init configures the pin off", "[espidfcpp_led]")
{
    Led led = Led::create(kFirstPin);
    TEST_ASSERT_EQUAL(ESP_OK, led.init());
    expect_level(kFirstPin, 0U);
    reset_pin(kFirstPin);
}

TEST_CASE("espidfcpp Led: write drives the pin high and low", "[espidfcpp_led]")
{
    Led led = Led::create(kFirstPin);
    TEST_ASSERT_EQUAL(ESP_OK, led.init());

    led.write(LedState::kOn);
    expect_level(kFirstPin, 1U);

    led.write(LedState::kOff);
    expect_level(kFirstPin, 0U);
    reset_pin(kFirstPin);
}

TEST_CASE("espidfcpp Led: last write wins", "[espidfcpp_led]")
{
    Led led = Led::create(kFirstPin);
    TEST_ASSERT_EQUAL(ESP_OK, led.init());

    led.write(LedState::kOn);
    led.write(LedState::kOff);
    led.write(LedState::kOn);
    expect_level(kFirstPin, 1U);
    reset_pin(kFirstPin);
}

TEST_CASE("espidfcpp SoftLed: read observes Led::write", "[espidfcpp_led]")
{
    SoftLed led{kFirstPin};
    TEST_ASSERT_EQUAL(ESP_OK, led.init());

    led.write(LedState::kOn);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(LedState::kOn),
                          static_cast<int>(led.read()));

    led.write(LedState::kOff);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(LedState::kOff),
                          static_cast<int>(led.read()));
    reset_pin(kFirstPin);
}

TEST_CASE("espidfcpp Led: two LEDs do not interfere", "[espidfcpp_led]")
{
    Led first = Led::create(kFirstPin);
    Led second = Led::create(kSecondPin);
    TEST_ASSERT_EQUAL(ESP_OK, first.init());
    TEST_ASSERT_EQUAL(ESP_OK, second.init());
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
