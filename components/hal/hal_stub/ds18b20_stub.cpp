// Host-side registry of the simulated DS18B20 sensors on the 1-Wire bus.
//
// The GPIO model in `onewire_bus.cpp` answers the bit-banged protocol using
// this list. The list is a fixed-capacity array in insertion order; the ROM
// ID for each sensor is derived deterministically from its number.
#include "hal_stub/ds18b20_stub.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace thermo::hal::stub {
namespace {

constexpr std::uint8_t kFamilyDs18b20 = 0x28;
constexpr std::size_t kNumberByteIndex = 6;
constexpr std::size_t kCrcIndex = 7;
constexpr std::uint8_t kCrcPolynomial = 0x8C;

// Dallas/Maxim CRC-8 (reflected polynomial 0x8C) over `data[0..len)`, the
// same algorithm as `detail::crc8()` in the DS18B20 protocol.
[[nodiscard]] constexpr std::uint8_t crc8(std::uint8_t const* data,
                                          std::size_t len) noexcept
{
    std::uint8_t crc = 0;
    for (std::size_t i = 0; i < len; ++i) {
        std::uint8_t in = data[i];
        for (int bit = 0; bit < 8; ++bit) {
            const std::uint8_t mix =
                static_cast<std::uint8_t>((crc ^ in) & 0x01U);
            crc = static_cast<std::uint8_t>(crc >> 1U);
            if (mix != 0U) {
                crc = static_cast<std::uint8_t>(crc ^ kCrcPolynomial);
            }
            in = static_cast<std::uint8_t>(in >> 1U);
        }
    }
    return crc;
}

struct Bus {
    std::array<Ds18b20StubSensor, kDs18b20StubCapacity> sensors{};
    std::size_t count = 0;
};

Bus& bus() noexcept
{
    static Bus instance;
    return instance;
}

[[nodiscard]] std::size_t find_number(std::uint8_t number) noexcept
{
    const auto& state = bus();
    for (std::size_t i = 0; i < state.count; ++i) {
        if (state.sensors[i].number == number) {
            return i;
        }
    }
    return state.count;
}

}  // namespace

std::array<std::uint8_t, 8> ds18b20_stub_device_id(std::uint8_t number) noexcept
{
    std::array<std::uint8_t, 8> id{};
    id[0] = kFamilyDs18b20;
    id[kNumberByteIndex] = number;
    id[kCrcIndex] = crc8(id.data(), kCrcIndex);
    return id;
}

void ds18b20_stub_reset() noexcept
{
    bus() = Bus{};
}

bool ds18b20_stub_add(std::uint8_t number) noexcept
{
    auto& state = bus();
    if (state.count >= kDs18b20StubCapacity ||
        find_number(number) < state.count) {
        return false;
    }
    state.sensors[state.count] = Ds18b20StubSensor{};
    state.sensors[state.count].number = number;
    ++state.count;
    return true;
}

bool ds18b20_stub_remove(std::uint8_t number) noexcept
{
    auto& state = bus();
    const std::size_t index = find_number(number);
    if (index >= state.count) {
        return false;
    }
    for (std::size_t i = index; i + 1 < state.count; ++i) {
        state.sensors[i] = state.sensors[i + 1];
    }
    state.sensors[state.count - 1] = Ds18b20StubSensor{};
    --state.count;
    return true;
}

bool ds18b20_stub_set(std::uint8_t number, std::int16_t centi,
                      Ds18b20TemperaturePresence presence) noexcept
{
    auto& state = bus();
    const std::size_t index = find_number(number);
    if (index >= state.count) {
        return false;
    }
    state.sensors[index].temperature_centi = centi;
    state.sensors[index].temperature_presence = presence;
    return true;
}

std::size_t ds18b20_stub_count() noexcept
{
    return bus().count;
}

Ds18b20StubSensor const* ds18b20_stub_sensor(std::size_t index) noexcept
{
    const auto& state = bus();
    if (index >= state.count) {
        return nullptr;
    }
    return &state.sensors[index];
}

}  // namespace thermo::hal::stub
