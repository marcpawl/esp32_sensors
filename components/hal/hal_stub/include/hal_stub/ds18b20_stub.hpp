// Host-only controls for the simulated DS18B20 1-Wire bus.
//
// The DS18B20 wrapper has no ESP-IDF driver API to inject readings: it
// bit-bangs an open-drain GPIO pin. On `linux` the GPIO model therefore
// simulates the devices on that pin, and these hooks let the simulator
// console describe the sensors attached to the bus. They have no ESP-IDF
// counterpart and exist only on the host.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace thermo::hal::stub {

// Mirrors `hardware_config::onewire_max_sensors`; `hal_stub` sits below
// `hwconfig` and cannot include it.
inline constexpr std::size_t kDs18b20StubCapacity = 3;

enum class Ds18b20TemperaturePresence : std::uint8_t {
    kUnknown = 0,
    kKnown,
};

struct Ds18b20StubSensor {
    std::uint8_t number{};
    std::int16_t temperature_centi{};
    Ds18b20TemperaturePresence temperature_presence{
        Ds18b20TemperaturePresence::kUnknown};
};

// The 8-byte ROM ID for `number` in on-wire order: family 0x28, five zero
// serial bytes, the number byte, then the Dallas/Maxim CRC-8.
[[nodiscard]] std::array<std::uint8_t, 8> ds18b20_stub_device_id(
    std::uint8_t number) noexcept;

// Forget every attached sensor; a fresh process starts empty.
void ds18b20_stub_reset() noexcept;

// Append a sensor in insertion order. Returns false when the bus is full or
// the number is already present.
[[nodiscard]] bool ds18b20_stub_add(std::uint8_t number) noexcept;

// Unplug a sensor. Returns false when the number is absent.
[[nodiscard]] bool ds18b20_stub_remove(std::uint8_t number) noexcept;

// Set a sensor's temperature and presence flag. Returns false when the number
// is absent.
[[nodiscard]] bool ds18b20_stub_set(
    std::uint8_t number, std::int16_t centi,
    Ds18b20TemperaturePresence presence) noexcept;

[[nodiscard]] std::size_t ds18b20_stub_count() noexcept;

// Returns nullptr when `index >= ds18b20_stub_count()`.
[[nodiscard]] Ds18b20StubSensor const* ds18b20_stub_sensor(
    std::size_t index) noexcept;

}  // namespace thermo::hal::stub
