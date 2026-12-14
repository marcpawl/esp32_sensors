// Virtual DS18B20 1-Wire bus for the linux GPIO model.
//
// The DS18B20 wrapper bit-bangs an open-drain GPIO line using microsecond
// slots from `esp_rom_delay_us()`. On the host that delay is covered by the
// `esp_rom_sys.h` shim in this component, which calls
// `hal_stub_esp_rom_delay_us()`: time advances virtually instead of sleeping,
// and this file runs the wire protocol against the sensor list in
// `ds18b20_stub.cpp`. The result is deterministic decoding of reset pulses,
// bit slots, Dallas search, and scratchpad reads.
#include "onewire_bus.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

#include "hal_stub/ds18b20_stub.hpp"

namespace thermo::hal::stub::detail {
namespace {

using Micros = std::uint64_t;

// Virtual timing thresholds. The driver drives the line specifically as:
// reset low 480 us; write-0 low 60 us; write-1 and read low 6 us; read
// sample 9 us after release. The thresholds sit between those values.
constexpr Micros kResetMinLowUs = 200;
constexpr Micros kWriteZeroMinLowUs = 30;
constexpr Micros kPresenceDelayUs = 15;
constexpr Micros kPresenceLowUs = 120;
constexpr Micros kReadLowUs = 60;

constexpr std::uint8_t kSearchRom = 0xF0;
constexpr std::uint8_t kMatchRom = 0x55;
constexpr std::uint8_t kSkipRom = 0xCC;
constexpr std::uint8_t kConvertT = 0x44;
constexpr std::uint8_t kReadScratchpad = 0xBE;
constexpr std::uint8_t kCrcPolynomial = 0x8C;
constexpr std::size_t kRomBytes = 8;
constexpr std::size_t kScratchpadBytes = 9;
constexpr std::uint8_t kScratchpadBits =
    static_cast<std::uint8_t>(kScratchpadBytes * 8);
constexpr std::uint8_t kRomBits = 64;

enum class Attachment : std::uint8_t { kDetached = 0, kAttached };
enum class BitValue : std::uint8_t { kZero = 0, kOne };
enum class SlotKind : std::uint8_t { kWrite = 0, kRead };
enum class Phase : std::uint8_t {
    kIdle = 0,
    kCommand,
    kFunction,
    kMatchRom,
    kSearch,
    kReadScratchpad,
    kIgnore,
};
enum class SearchSubPhase : std::uint8_t {
    kIdBit = 0,
    kComplementBit,
    kDirection,
};

struct State {
    Attachment attachment{Attachment::kDetached};
    LineLevel master_level{LineLevel::kHigh};
    Micros now_us{};
    Micros fall_us{};
    SlotKind slot_kind{SlotKind::kWrite};
    Phase phase{Phase::kIdle};
    std::uint8_t command_bits{};
    std::uint8_t command_byte{};
    std::uint8_t function_bits{};
    std::uint8_t function_byte{};
    std::uint8_t match_bit_index{};
    std::array<std::uint8_t, kRomBytes> match_rom{};
    std::uint8_t active_mask{};
    std::uint8_t addressed_mask{};
    std::uint8_t search_bit{};
    SearchSubPhase search_sub{SearchSubPhase::kIdBit};
    std::uint8_t scratchpad_bit{};
    std::array<std::uint8_t, kScratchpadBytes> scratchpad{};
    std::array<std::optional<std::int16_t>, kDs18b20StubCapacity> latches{};
    Micros presence_start{};
    Micros presence_end{};
    Micros read_low_start{};
    Micros read_low_end{};
};

State& state() noexcept
{
    static State instance;
    return instance;
}

// Dallas/Maxim CRC-8 (reflected polynomial 0x8C), matching
// `detail::crc8()` in the DS18B20 protocol.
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

[[nodiscard]] std::uint8_t all_sensor_mask() noexcept
{
    const std::size_t count = ds18b20_stub_count();
    return static_cast<std::uint8_t>((1U << count) - 1U);
}

[[nodiscard]] BitValue rom_bit(std::array<std::uint8_t, kRomBytes> const& rom,
                               std::uint8_t bit_index) noexcept
{
    const std::uint8_t byte = rom[static_cast<std::size_t>(bit_index / 8U)];
    const std::uint8_t mask = static_cast<std::uint8_t>(1U << (bit_index % 8U));
    return (byte & mask) != 0U ? BitValue::kOne : BitValue::kZero;
}

// True when every active device's ROM bit at the search position equals
// `expected`; with no active device the open-drain bus stays high.
[[nodiscard]] bool active_rom_bits_all(BitValue expected) noexcept
{
    const auto& current = state();
    const std::size_t count = ds18b20_stub_count();
    for (std::size_t i = 0; i < count; ++i) {
        if ((current.active_mask & (1U << i)) == 0U) {
            continue;
        }
        const auto* sensor = ds18b20_stub_sensor(i);
        if (sensor == nullptr) {
            continue;
        }
        const auto rom = ds18b20_stub_device_id(sensor->number);
        if (rom_bit(rom, current.search_bit) != expected) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] BitValue read_bit_for_slot() noexcept
{
    const auto& current = state();
    if (current.phase == Phase::kSearch) {
        if (current.search_sub == SearchSubPhase::kIdBit) {
            return active_rom_bits_all(BitValue::kOne) ? BitValue::kOne
                                                       : BitValue::kZero;
        }
        if (current.search_sub == SearchSubPhase::kComplementBit) {
            return active_rom_bits_all(BitValue::kZero) ? BitValue::kOne
                                                        : BitValue::kZero;
        }
    }
    if (current.phase == Phase::kReadScratchpad) {
        const std::uint8_t byte = static_cast<std::uint8_t>(
            current.scratchpad[current.scratchpad_bit / 8U]);
        const bool high = ((byte >> (current.scratchpad_bit % 8U)) & 1U) != 0U;
        return high ? BitValue::kOne : BitValue::kZero;
    }
    return BitValue::kOne;
}

[[nodiscard]] bool is_read_slot() noexcept
{
    const auto& current = state();
    if (current.phase == Phase::kSearch) {
        return current.search_sub != SearchSubPhase::kDirection;
    }
    return current.phase == Phase::kReadScratchpad;
}

[[nodiscard]] std::int16_t encode_raw(std::int16_t centi) noexcept
{
    // Round centi-degrees to the nearest 12-bit DS18B20 LSB (1/16 degC);
    // the driver decodes raw * 100 / 16 with truncation.
    const std::int32_t scaled = static_cast<std::int32_t>(centi) * 16;
    const std::int32_t rounded =
        scaled >= 0 ? (scaled + 50) / 100 : (scaled - 50) / 100;
    if (rounded > std::numeric_limits<std::int16_t>::max()) {
        return std::numeric_limits<std::int16_t>::max();
    }
    if (rounded < std::numeric_limits<std::int16_t>::min()) {
        return std::numeric_limits<std::int16_t>::min();
    }
    return static_cast<std::int16_t>(rounded);
}

[[nodiscard]] std::size_t first_addressed_sensor() noexcept
{
    const auto& current = state();
    const std::size_t count = ds18b20_stub_count();
    for (std::size_t i = 0; i < count; ++i) {
        if ((current.addressed_mask & (1U << i)) != 0U) {
            return i;
        }
    }
    return count;
}

void begin_command() noexcept
{
    auto& current = state();
    current.phase = Phase::kCommand;
    current.command_bits = 0;
    current.command_byte = 0;
    current.function_bits = 0;
    current.function_byte = 0;
    current.match_bit_index = 0;
    current.match_rom.fill(0);
    current.active_mask = 0;
    current.addressed_mask = 0;
    current.search_bit = 0;
    current.search_sub = SearchSubPhase::kIdBit;
    current.scratchpad_bit = 0;
}

void handle_reset(Micros release_time) noexcept
{
    auto& current = state();
    begin_command();
    current.slot_kind = SlotKind::kWrite;
    current.read_low_start = 0;
    current.read_low_end = 0;
    if (ds18b20_stub_count() > 0U) {
        current.presence_start = release_time + kPresenceDelayUs;
        current.presence_end = release_time + kPresenceLowUs;
    } else {
        current.presence_start = 0;
        current.presence_end = 0;
    }
}

void finish_command(std::uint8_t command) noexcept
{
    auto& current = state();
    if (command == kSearchRom) {
        current.phase = Phase::kSearch;
        current.active_mask = all_sensor_mask();
        current.search_bit = 0;
        current.search_sub = SearchSubPhase::kIdBit;
        return;
    }
    if (command == kMatchRom) {
        current.phase = Phase::kMatchRom;
        current.match_bit_index = 0;
        current.match_rom.fill(0);
        return;
    }
    if (command == kSkipRom) {
        current.addressed_mask = all_sensor_mask();
        current.phase = Phase::kFunction;
        current.function_bits = 0;
        current.function_byte = 0;
        return;
    }
    current.phase = Phase::kIgnore;
}

void finish_function_command(std::uint8_t command) noexcept
{
    auto& current = state();
    if (command == kConvertT) {
        const std::size_t count = ds18b20_stub_count();
        for (std::size_t i = 0; i < count; ++i) {
            if ((current.addressed_mask & (1U << i)) == 0U) {
                continue;
            }
            const auto* sensor = ds18b20_stub_sensor(i);
            if (sensor == nullptr) {
                continue;
            }
            if (sensor->temperature_centi.has_value()) {
                current.latches[i] =
                    encode_raw(sensor->temperature_centi.value());
            } else {
                current.latches[i] = std::nullopt;
            }
        }
        current.phase = Phase::kIgnore;
        return;
    }
    if (command == kReadScratchpad) {
        current.scratchpad.fill(0xFF);
        const std::size_t index = first_addressed_sensor();
        if (index < ds18b20_stub_count()) {
            const auto latched = current.latches[index];
            const std::uint16_t raw_bits =
                latched.has_value()
                    ? static_cast<std::uint16_t>(latched.value())
                    : static_cast<std::uint16_t>(0);
            current.scratchpad[0] = static_cast<std::uint8_t>(raw_bits & 0xFFU);
            current.scratchpad[1] = static_cast<std::uint8_t>(raw_bits >> 8U);
            current.scratchpad[2] = 0x4B;
            current.scratchpad[3] = 0x46;
            current.scratchpad[4] = 0x7F;
            current.scratchpad[8] =
                crc8(current.scratchpad.data(), kScratchpadBytes - 1);
            if (!latched.has_value()) {
                current.scratchpad[8] =
                    static_cast<std::uint8_t>(current.scratchpad[8] ^ 0xFFU);
            }
        }
        current.scratchpad_bit = 0;
        current.phase = Phase::kReadScratchpad;
        return;
    }
    current.phase = Phase::kIgnore;
}

void finish_search_write(BitValue direction) noexcept
{
    auto& current = state();
    std::uint8_t kept = 0;
    const std::size_t count = ds18b20_stub_count();
    for (std::size_t i = 0; i < count; ++i) {
        if ((current.active_mask & (1U << i)) == 0U) {
            continue;
        }
        const auto* sensor = ds18b20_stub_sensor(i);
        if (sensor == nullptr) {
            continue;
        }
        const auto rom = ds18b20_stub_device_id(sensor->number);
        if (rom_bit(rom, current.search_bit) == direction) {
            kept = static_cast<std::uint8_t>(kept | (1U << i));
        }
    }
    current.active_mask = kept;
    if (static_cast<std::uint8_t>(current.search_bit + 1U) >= kRomBits) {
        current.phase = Phase::kIgnore;
        return;
    }
    ++current.search_bit;
    current.search_sub = SearchSubPhase::kIdBit;
}

void handle_write(BitValue bit) noexcept
{
    auto& current = state();
    switch (current.phase) {
        case Phase::kCommand:
            if (bit == BitValue::kOne) {
                current.command_byte = static_cast<std::uint8_t>(
                    current.command_byte | (1U << current.command_bits));
            }
            ++current.command_bits;
            if (current.command_bits >= 8U) {
                const std::uint8_t command = current.command_byte;
                current.command_bits = 0;
                current.command_byte = 0;
                finish_command(command);
            }
            break;
        case Phase::kFunction:
            if (bit == BitValue::kOne) {
                current.function_byte = static_cast<std::uint8_t>(
                    current.function_byte | (1U << current.function_bits));
            }
            ++current.function_bits;
            if (current.function_bits >= 8U) {
                const std::uint8_t command = current.function_byte;
                current.function_bits = 0;
                current.function_byte = 0;
                finish_function_command(command);
            }
            break;
        case Phase::kMatchRom:
            if (bit == BitValue::kOne) {
                const std::size_t index = current.match_bit_index;
                current.match_rom[index / 8U] = static_cast<std::uint8_t>(
                    current.match_rom[index / 8U] | (1U << (index % 8U)));
            }
            ++current.match_bit_index;
            if (current.match_bit_index >= kRomBits) {
                current.addressed_mask = 0;
                const std::size_t count = ds18b20_stub_count();
                for (std::size_t i = 0; i < count; ++i) {
                    const auto* sensor = ds18b20_stub_sensor(i);
                    if (sensor == nullptr) {
                        continue;
                    }
                    if (ds18b20_stub_device_id(sensor->number) ==
                        current.match_rom) {
                        current.addressed_mask = static_cast<std::uint8_t>(
                            current.addressed_mask | (1U << i));
                    }
                }
                current.phase = Phase::kFunction;
                current.function_bits = 0;
                current.function_byte = 0;
            }
            break;
        case Phase::kSearch:
            if (current.search_sub == SearchSubPhase::kDirection) {
                finish_search_write(bit);
            }
            break;
        default:
            break;
    }
}

void advance_read() noexcept
{
    auto& current = state();
    if (current.phase == Phase::kSearch) {
        if (current.search_sub == SearchSubPhase::kIdBit) {
            current.search_sub = SearchSubPhase::kComplementBit;
        } else if (current.search_sub == SearchSubPhase::kComplementBit) {
            current.search_sub = SearchSubPhase::kDirection;
        }
        return;
    }
    if (current.phase == Phase::kReadScratchpad) {
        ++current.scratchpad_bit;
        if (current.scratchpad_bit >= kScratchpadBits) {
            current.scratchpad_bit = 0;
            current.phase = Phase::kIgnore;
        }
    }
}

void on_fall(Micros now) noexcept
{
    auto& current = state();
    current.fall_us = now;
    if (is_read_slot()) {
        current.slot_kind = SlotKind::kRead;
        if (read_bit_for_slot() == BitValue::kZero) {
            current.read_low_start = now;
            current.read_low_end = now + kReadLowUs;
        } else {
            current.read_low_start = 0;
            current.read_low_end = 0;
        }
        return;
    }
    current.slot_kind = SlotKind::kWrite;
}

void on_release(Micros now) noexcept
{
    auto& current = state();
    const Micros low_us = now - current.fall_us;
    if (low_us >= kResetMinLowUs) {
        handle_reset(now);
        return;
    }
    if (current.slot_kind == SlotKind::kRead) {
        advance_read();
        return;
    }
    const BitValue bit =
        low_us >= kWriteZeroMinLowUs ? BitValue::kZero : BitValue::kOne;
    handle_write(bit);
}

}  // namespace

void onewire_bus_attach() noexcept
{
    state() = State{};
    auto& current = state();
    current.attachment = Attachment::kAttached;
    current.master_level = LineLevel::kHigh;
}

void onewire_bus_detach() noexcept
{
    state() = State{};
}

void onewire_bus_drive(LineLevel level) noexcept
{
    auto& current = state();
    if (current.attachment != Attachment::kAttached ||
        level == current.master_level) {
        return;
    }
    current.master_level = level;
    if (level == LineLevel::kLow) {
        on_fall(current.now_us);
    } else {
        on_release(current.now_us);
    }
}

int onewire_bus_read_level() noexcept
{
    const auto& current = state();
    if (current.attachment != Attachment::kAttached) {
        return 1;
    }
    const bool driven_low = current.master_level == LineLevel::kLow ||
                            (current.now_us >= current.presence_start &&
                             current.now_us < current.presence_end) ||
                            (current.now_us >= current.read_low_start &&
                             current.now_us < current.read_low_end);
    return driven_low ? 0 : 1;
}

void onewire_bus_delay_us(std::uint32_t us) noexcept
{
    auto& current = state();
    if (current.attachment == Attachment::kAttached) {
        current.now_us += us;
    }
}

}  // namespace thermo::hal::stub::detail

extern "C" void hal_stub_esp_rom_delay_us(std::uint32_t us) noexcept
{
    thermo::hal::stub::detail::onewire_bus_delay_us(us);
}
