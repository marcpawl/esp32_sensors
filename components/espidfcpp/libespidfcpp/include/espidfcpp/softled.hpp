// Software model of a GPIO-backed LED output. It observes a referenced `Led`
// and delegates initialization, writes, and pin lookup to that object.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/gpio.h"
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include "espidfcpp/led.hpp"

namespace thermo::espidfcpp {

// An LED whose level can be read back from software, like `SoftSwitch` reads
// the pin a switch is wired to. The referenced `Led` owns the pin and must
// outlive this observer. Initialization and writes are delegated to it.
class SoftLed {
  public:
    explicit SoftLed(Led& led) noexcept : led_(led) {}

    // Configures the referenced LED's pin as an output and drives it off.
    esp_err_t init() noexcept { return led_.init(); }

    // Drives the referenced LED to the requested state.
    void write(LedState state) noexcept { led_.write(state); }

    // The output pin this LED was built for.
    [[nodiscard]] Gpio gpio() const noexcept { return led_.gpio(); }

    // Reports the level currently on the pin as an LED state.
    [[nodiscard]] LedState read() const noexcept
    {
        return gpio_get_level(led_.gpio().as_gpio_num_t()) == 0
                   ? LedState::kOff
                   : LedState::kOn;
    }

  private:
    Led& led_;
};

}  // namespace thermo::espidfcpp
