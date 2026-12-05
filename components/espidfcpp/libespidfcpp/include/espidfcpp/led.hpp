// Single GPIO-backed LED output. Construction configures the pin as an
// input/output and drives it off; `write()` then drives it high for `kOn` and
// low for `kOff`.
#pragma once

#include <cstdint>

#include "espidfcpp/gpio.hpp"

namespace thermo::espidfcpp {

// State of a single output. `kOff` is de-energized, `kOn` is energized.
enum class LedState : std::uint8_t {
    kOff = 0,
    kOn,
};

// Drives one LED wired (through a current-limiting resistor) to a GPIO.
class Led {
  public:
    // `gpio` is the output pin.
    explicit Led(Gpio gpio) noexcept;

    Led(Led const&) = delete;
    Led(Led&&) noexcept = default;
    ~Led() = default;
    Led& operator=(Led const&) = delete;
    Led& operator=(Led&&) = delete;

    [[nodiscard]] static Led create(Gpio gpio) noexcept { return Led(gpio); }

    // Drives the LED to the requested state.
    void write(LedState state) noexcept;

    // The output pin this LED was built for.
    [[nodiscard]] Gpio gpio() const noexcept { return gpio_; }

  private:
    // Configures the pin as an input/output and drives it off. Called once by
    // the constructor; a driver failure aborts through ESP_ERROR_CHECK.
    void init() noexcept;

    Gpio const gpio_;
};

}  // namespace thermo::espidfcpp
