// Board GPIO assignments (§2.4).
//
// This header is the *single* definition of the physical pin map, shared by
// every consumer: the firmware's device wiring, the `hal_common` `BoardPins`
// defaults, and the host test scenarios. Sharing one definition — rather than
// each layer hard-coding its own numbers — keeps the firmware, the HAL
// defaults, and the spec (§2.4) from drifting apart. The `test` namespace
// below is the one exception: those pins are a unit-test resource and are
// never part of the physical wiring.
//
// Values follow Specification.md Rev 13 §2.4 (GPIO 34 is input-only, so the
// battery divider must keep its input below ~2.5 V at maximum battery voltage).
//
// The constants carry the shared `hal::Gpio` type rather than an `int`, so the
// pin map itself cannot be mixed up with another number. A caller that needs
// the raw pin number (a legacy driver, a bit mask) asks for it with
// `as_int()`.
#pragma once

#include "hal/gpio.hpp"

namespace thermo::pins {

// §2.4 GPIO assignment.
constexpr hal::Gpio kWireBus{4};  // 1-Wire bus (DS18B20 x3 + 4.7k pull-up)
constexpr hal::Gpio kConfig{1};   // Mode sense: Configure (HIGH == configure)
constexpr hal::Gpio kRun{2};      // Mode sense: Run (HIGH == run)
constexpr hal::Gpio kResetButton{15};  // Factory-reset input (active-high)
constexpr hal::Gpio kBatteryAdc{34};   // Battery voltage ADC (via divider)
constexpr hal::Gpio kDividerGate{25};  // Optional divider gate (P-MOSFET)

// Unit-test-only pins. These are spare, output-capable GPIOs used by the
// `libespidfcpp` wrapper cases; they must never be connected on the physical
// board or in the Wokwi diagram. They live here because that test component
// sits below `logic` and cannot include `logic/pin_map.hpp`.
namespace test {

constexpr hal::Gpio kSoftSwitch1{5};   // Switch and ISR cases, first pin
constexpr hal::Gpio kSoftSwitch2{18};  // Switch and ISR cases, second pin
constexpr hal::Gpio kSoftLed1{6};      // LED cases, first pin
constexpr hal::Gpio kSoftLed2{7};      // LED cases, second pin
constexpr hal::Gpio kDs18b20{8};       // DS18B20 public-wrapper cases

}  // namespace test

}  // namespace thermo::pins
