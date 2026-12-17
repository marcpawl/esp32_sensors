// Configuration for the esp32 board and its attached peripherals

#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/gpio.h"
#pragma GCC diagnostic pop

// NOLINTEND

namespace thermo::hardware_config {

inline constexpr auto onewire_max_sensors = 3;

// Pins on ESP32

// Mode sense: Configure
inline constexpr auto kSwitchConfig{GPIO_NUM_1};
// Mode sense: Run
inline constexpr auto kSwitchRun{GPIO_NUM_2};
// 1-Wire bus + pull-up
inline constexpr auto kWireBus{GPIO_NUM_4};
// 3.3V power bus.
inline constexpr auto kPower{GPIO_NUM_5};
// Test pin must be unconnected
inline constexpr auto kSoftSwitch1{GPIO_NUM_6};
// Test pin must be unconnected
inline constexpr auto kSoftLed1{GPIO_NUM_7};
// Test pin must be unconnected
inline constexpr auto kSoftLed2{GPIO_NUM_8};
// Test pin must be unconnected
inline constexpr auto kSoftDs18b20{GPIO_NUM_9};
// Test pin must be unconnected
inline constexpr auto kSoftPower{GPIO_NUM_10};
// Test pin must be unconnected
inline constexpr auto kSoftSwitch2{GPIO_NUM_11};

// Factory-reset input
inline constexpr auto kResetButton{GPIO_NUM_15};
// Red LED
inline constexpr auto kLedRed{GPIO_NUM_16};
// Green LED
inline constexpr auto kLedGreen{GPIO_NUM_17};
// Battery voltage ADC
inline constexpr auto kBatteryAdc{GPIO_NUM_34};

}  // namespace thermo::hardware_config
