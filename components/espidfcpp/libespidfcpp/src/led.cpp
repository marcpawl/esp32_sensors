// Configures the LED's pin as an input/output and drives it to the requested
// level.
#include "espidfcpp/led.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/gpio.h"
#include "esp_err.h"
#pragma GCC diagnostic pop

// NOLINTEND

namespace thermo::espidfcpp {

Led::Led(Gpio gpio) noexcept : gpio_(gpio)
{
    init();
}

void Led::init() noexcept
{
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = 1ULL << gpio_.as_gpio_num_t();
    // Input+output, not output-only: `SoftLed` observes the LED by reading the
    // pad, and `gpio_get_level()` returns 0 on an output-only pad.
    cfg.mode = GPIO_MODE_INPUT_OUTPUT;
    cfg.pull_up_en = GPIO_PULLUP_DISABLE;
    cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cfg.intr_type = GPIO_INTR_DISABLE;
    ESP_ERROR_CHECK(gpio_config(&cfg));
    ESP_ERROR_CHECK(gpio_set_level(gpio_.as_gpio_num_t(), 0U));
}

void Led::write(LedState state) noexcept
{
    (void)gpio_set_level(gpio_.as_gpio_num_t(),
                         state == LedState::kOn ? 1U : 0U);
}

}  // namespace thermo::espidfcpp
