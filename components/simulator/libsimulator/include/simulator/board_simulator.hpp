#pragma once

#include <atomic>
#include <cstdint>
#include "espidfcpp/soft_power_gpio.hpp"
#include "espidfcpp/softled.hpp"
#include "espidfcpp/softswitch.hpp"
#include "logic/board.hpp"
#include "simulator/volatile_rtc_data_store.hpp"

namespace thermo::simulator {

class BoardSimulator : public logic::Board {
  public:
    using SoftLed = espidfcpp::SoftLed;
    using SoftPowerGpio = espidfcpp::SoftPowerGpio;
    using SoftSwitch = espidfcpp::SoftSwitch;

    enum class Power : std::uint8_t { Off = 0, On };

    BoardSimulator() noexcept
        : logic::Board(),
          soft_switch_config{switch_config_},
          soft_switch_run{switch_run_},
          soft_led_red{led_red_},
          soft_led_green{led_green_},
          soft_power_gpio{power_gpio_}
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
    SoftPowerGpio soft_power_gpio;

    // Retained across a simulated restart only by donny.py preserving the
    // protocol fields, never by the emulated flash image.
    VolatileRtcDataStore rtc_data_store;
};

}  // namespace thermo::simulator
