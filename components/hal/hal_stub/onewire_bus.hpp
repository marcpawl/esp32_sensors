// Private bridge between the GPIO stub and the virtual 1-Wire bus.
//
// `gpio_stub.cpp` forwards operations on an open-drain input/output pin to
// these hooks; `onewire_bus.cpp` owns the virtual clock and DS18B20 traffic.
#pragma once

#include <cstdint>

namespace thermo::hal::stub::detail {

enum class LineLevel : std::uint8_t { kLow = 0, kHigh };

void onewire_bus_attach() noexcept;
void onewire_bus_detach() noexcept;
void onewire_bus_drive(LineLevel level) noexcept;
[[nodiscard]] int onewire_bus_read_level() noexcept;
void onewire_bus_delay_us(std::uint32_t us) noexcept;

}  // namespace thermo::hal::stub::detail

// Implemented here for the `esp_rom_sys.h` shim: advance the virtual clock
// instead of sleeping so the driver's microsecond slots stay deterministic.
extern "C" void hal_stub_esp_rom_delay_us(std::uint32_t us) noexcept;
