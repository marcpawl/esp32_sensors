// Single GPIO-backed power output. Construction configures the pin as an
// input/output and drives it off; `on()` drives it high and `off()` low.
#pragma once

#include <cstdint>

#include "espidfcpp/gpio.hpp"

namespace thermo::espidfcpp {

// State of a single power output. `kOff` is unpowered, `kOn` is powered.
enum class PowerState : std::uint8_t {
    kOff = 0,
    kOn,
};

// Switches power to a load wired to a GPIO.
class PowerGpio {
  public:
    // `gpio` is the output pin.
    explicit PowerGpio(Gpio gpio) noexcept;

    PowerGpio(PowerGpio const&) = delete;
    PowerGpio(PowerGpio&&) noexcept = default;
    ~PowerGpio() = default;
    PowerGpio& operator=(PowerGpio const&) = delete;
    PowerGpio& operator=(PowerGpio&&) = delete;

    // Drives the pin high, powering the load.
    void on() noexcept;

    // Drives the pin low, removing power from the load.
    void off() noexcept;

    // The output pin this power switch was built for.
    [[nodiscard]] Gpio gpio() const noexcept { return gpio_; }

  private:
    // Configures the pin as an input/output and drives it off. Called once by
    // the constructor; a driver failure aborts through ESP_ERROR_CHECK.
    void init() noexcept;

    Gpio const gpio_;
};

}  // namespace thermo::espidfcpp
