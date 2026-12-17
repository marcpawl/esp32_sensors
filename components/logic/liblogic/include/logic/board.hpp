#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/gpio.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include "espidfcpp/ds18b20.hpp"
#include "espidfcpp/led.hpp"
#include "espidfcpp/power_gpio.hpp"
#include "espidfcpp/switch.hpp"
#include "logic/pin_map.hpp"

namespace thermo::logic {

class Board {
  public:
    Board() noexcept
        : switch_config_(logic::pins::kSwitchConfig),
          switch_run_(logic::pins::kSwitchRun)
    {
        (void)gpio_install_isr_service(0);
    }

    Board(Board const&) = delete;
    Board(Board&&) = delete;
    ~Board() = default;
    Board& operator=(Board const&) = delete;
    Board& operator=(Board&&) = delete;

    using Led = espidfcpp::Led;
    using PowerGpio = espidfcpp::PowerGpio;
    using Switch = espidfcpp::Switch;
    using Ds18b20 = espidfcpp::Ds18b20;

    // The Configure-mode sense switch (one pole of the 3-position switch).
    [[nodiscard]] Switch& switch_config() noexcept { return switch_config_; }

    [[nodiscard]] espidfcpp::Switch const& switch_config() const noexcept
    {
        return switch_config_;
    }

    // The Run-mode sense switch (one pole of the 3-position switch).
    [[nodiscard]] espidfcpp::Switch& switch_run() noexcept
    {
        return switch_run_;
    }

    [[nodiscard]] Switch const& switch_run() const noexcept
    {
        return switch_run_;
    }

    // The factory-reset button (active-high, internal pull-down).
    [[nodiscard]] Switch& reset_button() noexcept { return reset_button_; }

    [[nodiscard]] Switch const& reset_button() const noexcept
    {
        return reset_button_;
    }

    [[nodiscard]] Led const& led_red() const noexcept { return led_red_; }

    [[nodiscard]] Led& led_red() noexcept { return led_red_; }

    [[nodiscard]] Led const& led_green() const noexcept { return led_green_; }

    [[nodiscard]] Led& led_green() noexcept { return led_green_; }

    [[nodiscard]] Ds18b20& sensors() noexcept { return sensors_; }

    [[nodiscard]] Ds18b20 const& sensors() const noexcept { return sensors_; }

    // The switched 3.3 V supply for the DS18B20 sensors.
    [[nodiscard]] PowerGpio& power() noexcept { return power_gpio_; }

    [[nodiscard]] PowerGpio const& power() const noexcept
    {
        return power_gpio_;
    }

  protected:
    Switch switch_config_;
    Switch switch_run_;
    Switch reset_button_{logic::pins::kResetButton};
    Led led_red_{logic::pins::kLedRed};
    Led led_green_{logic::pins::kLedGreen};
    Ds18b20 sensors_{logic::pins::kWireBus};
    // Named `power_gpio_` so it does not hide `BoardSimulator::power_`.
    PowerGpio power_gpio_{logic::pins::kPower};
};

}  // namespace thermo::logic
