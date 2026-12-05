// DS18B20 ROM-ID formatting and parsing (§5.1.3, §6.1).
//
// Part of the `liblogic` component: the textual form of a ROM ID is
// board-independent vocabulary shared by the sensor layer, the configuration
// UI, and the payload. The ROM ID *type* itself (`thermo::hal::RomId`) is the
// HAL's data, defined in the implementation-free `hal_common` component
// (`hal/ds18b20_types.hpp`); converting it to and from text is application
// behaviour and lives here, as free functions, so no behaviour is attached to
// the hardware vocabulary.
//
// Free of ESP-IDF dependencies, so the hex round-trip and the validation rules
// build for the `linux` target and are covered by `test/main/test_rom_id.cpp`.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <optional>
#include <string_view>

#include <cstddef>
#include <cstdint>

#include "hal/ds18b20_types.hpp"  // RomId
#include "utility/static_string.hpp"

namespace thermo::logic {

// The canonical text form of a ROM ID: 16 uppercase hex characters, no
// separator (§5.1.3, §6.1). Fixed capacity, because the length is fixed by
// `hal::kRomIdBytes`; no heap is needed to format an identity.
using RomIdHex = thermo::utility::static_string<2 * hal::kRomIdBytes>;

// Renders `rom` as 16 uppercase hex characters, no separator (§5.1.3, §6.1).
[[nodiscard]] constexpr RomIdHex rom_id_to_hex(const hal::RomId& rom) noexcept
{
    // 8 bytes -> 16 uppercase hex chars, no separator. Writing each nibble
    // explicitly also keeps the buffer fully initialised for GCC's analyzer.
    constexpr char digits[] = "0123456789ABCDEF";
    RomIdHex hex;
    for (const std::uint8_t byte : rom.bytes) {
        hex.push_back(digits[byte >> 4]);
        hex.push_back(digits[byte & 0x0F]);
    }
    return hex;
}

// Parses exactly 16 hex characters (case-insensitive) into a ROM ID. Returns
// `std::nullopt` for a wrong length or a non-hex character; it never silently
// produces a different identity (the config keys are stored in the canonical
// `rom_id_to_hex()` form, §5.1.3).
[[nodiscard]] constexpr std::optional<hal::RomId> rom_id_from_hex(
    std::string_view hex) noexcept
{
    hal::RomId id{};
    // ROM IDs are always exactly 16 hex characters.
    if (hex.size() != 2 * hal::kRomIdBytes) {
        return std::nullopt;
    }
    constexpr auto nibble = [](char c) constexpr -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    };
    for (std::size_t i = 0; i < id.bytes.size(); ++i) {
        const int hi = nibble(hex[i * 2]);
        const int lo = nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        id.bytes[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return id;
}

}  // namespace thermo::logic
