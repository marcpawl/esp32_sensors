// Board GPIO assignments (§2.4).
//
// This header is the single definition of the pin map used by `logic::Board`
// and the host simulator. Sharing one definition — rather than each layer
// hard-coding its own numbers — keeps the firmware, the simulator, and the
// spec (§2.4) from drifting apart.
//
// Values follow Specification.md Rev 13 §2.4 (GPIO 34 is input-only, so the
// battery divider must keep its input below ~2.5 V at maximum battery voltage).
//
// The constants carry the shared `espidfcpp::Gpio` type rather than an `int`,
// so the pin map itself cannot be mixed up with another number. A caller that
// needs the raw pin number (a legacy driver, a bit mask) asks for it with
// `as_gpio_num_t()`.
#pragma once

#include "espidfcpp/gpio.hpp"
#include "hwconfig/hwconfig.hpp"

namespace thermo::logic::pins {

// §2.4 GPIO assignment.
constexpr espidfcpp::Gpio kWireBus{
    hardware_config::kWireBus};  // 1-Wire bus + pull-up
constexpr espidfcpp::Gpio kPower{hardware_config::kPower};    // 3.3V power bus
constexpr espidfcpp::Gpio kLedRed{hardware_config::kLedRed};  // Red LED
constexpr espidfcpp::Gpio kLedGreen{hardware_config::kLedGreen};  // Green LED
constexpr espidfcpp::Gpio kSwitchConfig{
    hardware_config::kSwitchConfig};  // Mode sense: Configure
constexpr espidfcpp::Gpio kSwitchRun{
    hardware_config::kSwitchRun};  // Mode sense: Run
constexpr espidfcpp::Gpio kResetButton{
    hardware_config::kResetButton};  // Factory-reset input
constexpr espidfcpp::Gpio kBatteryAdc{
    hardware_config::kBatteryAdc};  // Battery voltage ADC

}  // namespace thermo::logic::pins
