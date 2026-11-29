// Single GPIO-backed LED output. `write()` drives the pin high for `kOn` and
// low for `kOff`; the output is off until `write()` says otherwise.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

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

    // Configures the pin as an output and drives it off. Must be called before
    // write().
    esp_err_t init() noexcept;

    // Drives the LED to the requested state.
    void write(LedState state) noexcept;

    // The output pin this LED was built for.
    [[nodiscard]] Gpio gpio() const noexcept { return gpio_; }

  private:
    Gpio const gpio_;
};

}  // namespace thermo::espidfcpp
