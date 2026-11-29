// Software model of a GPIO-backed LED output. It adds only a way to observe
// the pin level; all writes go through the inherited `Led::write()`.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/gpio.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include "espidfcpp/led.hpp"

namespace thermo::espidfcpp {

// An LED whose level can be read back from software, like `SoftSwitch` reads
// the pin a switch is wired to. `write()` is unchanged: it still drives the
// same GPIO output directly.
class SoftLed : public Led {
  public:
    explicit SoftLed(Gpio gpio) noexcept : Led(gpio) {}

    // Reports the level currently on the pin as an LED state.
    [[nodiscard]] LedState read() const noexcept
    {
        return gpio_get_level(gpio().as_gpio_num_t()) == 0 ? LedState::kOff
                                                           : LedState::kOn;
    }
};

}  // namespace thermo::espidfcpp
