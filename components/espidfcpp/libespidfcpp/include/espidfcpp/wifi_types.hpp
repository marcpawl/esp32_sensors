// Shared vocabulary for the ESP-IDF C++ WiFi radio (§3.2, §3.9, §5.1.1).
//
// The credentials are inline fixed-capacity strings, so these types are
// trivially copyable and hold no ownership. Appending beyond capacity asserts
// instead of silently truncating; callers validate user input before building
// a configuration.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "utility/static_string.hpp"

namespace thermo::espidfcpp {

// Length limits from IEEE 802.11 (SSID ≤ 32 octets, PSK passphrase 8–63
// octets). The password buffer carries one extra byte for the terminating NUL.
inline constexpr std::size_t kMaxSsidLength = 32;
inline constexpr std::size_t kMinPasswordLength = 8;
inline constexpr std::size_t kMaxPasswordLength = 63;

enum class SsidVisibility : std::uint8_t { hidden = 0, visible };

enum class SsidPresence : std::uint8_t { absent = 0, present };

// Copies `text` (up to `Capacity - 1` bytes plus the NUL) into `buffer`.
template<std::size_t Capacity>
constexpr std::size_t copy_text(std::array<char, Capacity>& buffer,
                                const char* text) noexcept
{
    static_assert(Capacity >= 1);
    buffer.fill('\0');
    if (text == nullptr) {
        return 0;
    }
    std::size_t const length = std::min(std::strlen(text), Capacity - 1);
    assert(length < Capacity);
    std::memcpy(buffer.data(), text, length);
    return length;
}

// The persisted and driver-facing SoftAP configuration. `max_connections` is
// the number of clients the AP may serve at once.
struct AccessPointConfig {
    utility::static_string<kMaxSsidLength> ssid;
    utility::static_string<kMaxPasswordLength + 1> password;
    std::uint8_t channel = 1;
    std::uint8_t max_connections = 4;
    SsidVisibility visibility = SsidVisibility::visible;

    friend constexpr bool operator==(AccessPointConfig const&,
                                     AccessPointConfig const&) = default;
};

// The configuration for the station. An empty `ssid` means "no station
// configured"; the caller should treat that as "do not start the station".
struct StationConfig {
    std::array<char, kMaxSsidLength + 1> ssid{};
    std::array<char, kMaxPasswordLength + 1> password{};

    [[nodiscard]] constexpr SsidPresence ssid_presence() const noexcept
    {
        return ssid[0] == '\0' ? SsidPresence::absent : SsidPresence::present;
    }

    friend constexpr bool operator==(StationConfig const&,
                                     StationConfig const&) = default;
};

}  // namespace thermo::espidfcpp
