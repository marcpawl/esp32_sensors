#pragma once

#include <atomic>
#include <cstdint>
#include "espidfcpp/softled.hpp"
#include "espidfcpp/softswitch.hpp"
#include "logic/board.hpp"

namespace thermo::simulator {

class BoardSimulator : public logic::Board {
  public:
    using SoftLed = espidfcpp::SoftLed;
    using SoftSwitch = espidfcpp::SoftSwitch;

    enum class Power : std::uint8_t { Off = 0, On };

    BoardSimulator() noexcept
        : logic::Board(),
          soft_switch_config{switch_config_},
          soft_switch_run{switch_run_},
          soft_led_red{led_red_},
          soft_led_green{led_green_}
    {
    }

    BoardSimulator(BoardSimulator const&) = delete;
    BoardSimulator(BoardSimulator&&) = delete;
    ~BoardSimulator() = default;
    BoardSimulator& operator=(BoardSimulator const&) = delete;
    BoardSimulator& operator=(BoardSimulator&&) = delete;

    std::atomic<Power> power_{Power::Off};

    SoftSwitch soft_switch_config;
    SoftSwitch soft_switch_run;
    SoftLed soft_led_red;
    SoftLed soft_led_green;
};

}  // namespace thermo::simulator
