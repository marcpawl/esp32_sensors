#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/gpio.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include "espidfcpp/led.hpp"
#include "espidfcpp/switch.hpp"
#include "logic/pin_map.hpp"

namespace thermo::logic {

class Board {
  public:
    Board() noexcept
        : switch_config_(espidfcpp::Gpio{GPIO_NUM_1}),
          switch_run_(espidfcpp::Gpio{GPIO_NUM_2})
    {
        (void)gpio_install_isr_service(0);
    }

    Board(Board const&) = delete;
    Board(Board&&) = delete;
    ~Board() = default;
    Board& operator=(Board const&) = delete;
    Board& operator=(Board&&) = delete;

    using Led = espidfcpp::Led;
    using Switch = espidfcpp::Switch;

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

    [[nodiscard]] Led const& led_red() const noexcept { return led_red_; }

    [[nodiscard]] Led& led_red() noexcept { return led_red_; }

    [[nodiscard]] Led const& led_green() const noexcept { return led_green_; }

    [[nodiscard]] Led& led_green() noexcept { return led_green_; }

  protected:
    Switch switch_config_;
    Switch switch_run_;
    Led led_red_{logic::pins::kLedRed};
    Led led_green_{logic::pins::kLedGreen};
};

}  // namespace thermo::logic
