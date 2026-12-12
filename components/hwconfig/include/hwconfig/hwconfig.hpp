// Configuration for the esp32 board and its attached peripherals

#pragma once

namespace thermo::hardware_config {

inline constexpr auto onewire_max_sensors = 3;

// Pins on ESP32
inline constexpr auto kSoftSwitch1{5};   // Test pin must be unconnected
inline constexpr auto kSoftLed1{6};      // Test pin must be unconnected
inline constexpr auto kSoftLed2{7};      // Test pin must be unconnected
inline constexpr auto kSoftDs18b20{8};   // Test pin must be unconnected
inline constexpr auto kSoftSwitch2{18};  // Test pin must be unconnected

}  // namespace thermo::hardware_config
