// Software model of a GPIO-backed power output. It observes a referenced
// `PowerGpio` and delegates writes and pin lookup to that object.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/gpio.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include "espidfcpp/power_gpio.hpp"

namespace thermo::espidfcpp {

// A power switch whose level can be read back from software, like `SoftLed`
// reads the pin an LED is wired to. The referenced `PowerGpio` owns and
// configures the pin and must outlive this observer. Writes are delegated to
// it.
class SoftPowerGpio {
  public:
    explicit SoftPowerGpio(PowerGpio& power) noexcept : power_(power) {}

    // Drives the referenced power output on.
    void on() noexcept { power_.on(); }

    // Drives the referenced power output off.
    void off() noexcept { power_.off(); }

    // The output pin this power switch was built for.
    [[nodiscard]] Gpio gpio() const noexcept { return power_.gpio(); }

    // Reports the level currently on the pin as a power state.
    [[nodiscard]] PowerState read() const noexcept
    {
        return gpio_get_level(power_.gpio().as_gpio_num_t()) == 0
                   ? PowerState::kOff
                   : PowerState::kOn;
    }

  private:
    PowerGpio& power_;
};

}  // namespace thermo::espidfcpp
