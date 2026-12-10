// Shared, implementation-free types for the DS18B20 1-Wire thermometers
// (§2.1, §5.1.3, §6.1).
//
// This header is the shared DS18B20 vocabulary that still has non-driver
// consumers: the `RomId` device identity used by application configuration and
// the `kMaxSensors` bus capacity used by `logic::limits` and the
// `espidfcpp::Ds18b20` driver. The driver owns its own reading type in
// `espidfcpp/ds18b20.hpp`; this header carries no hardware or ESP-IDF
// dependency, so it can be shared by the firmware and by host tests.
//
// `RomId` is pure data: the struct holds the 8 raw bytes and compares by
// value, and nothing else. Its textual form is application behaviour, not
// hardware vocabulary, so the conversions are free functions in the
// `liblogic` component (`logic/rom_id.hpp`: `thermo::logic::rom_id_to_hex()` /
// `thermo::logic::rom_id_from_hex()`).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <array>

#include <cstddef>
#include <cstdint>

namespace thermo::hal {

// A DS18B20 ROM ID is always 8 bytes (family code + serial + CRC).
inline constexpr std::size_t kRomIdBytes = 8;

// The shared bus carries at most three DS18B20 sensors (§2.1). This is the
// system-wide capacity shared by the application logic and the driver's
// fixed-capacity reading list.
inline constexpr std::size_t kMaxSensors = 3;

// 8-byte DS18B20 ROM ID. The raw device identity; see `logic/rom_id.hpp` to
// render it as the §5.1.3 / §6.1 uppercase hex key or to parse one.
struct RomId {
    std::array<std::uint8_t, kRomIdBytes> bytes{};

    [[nodiscard]] constexpr bool operator==(const RomId& other) const noexcept
    {
        return bytes == other.bytes;
    }
};

}  // namespace thermo::hal
