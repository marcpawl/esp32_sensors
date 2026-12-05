// Shared vocabulary for the ESP-IDF C++ WiFi radio (§3.2, §3.9, §5.1.1).
//
// The credentials are inline fixed-capacity strings, so these types are
// trivially copyable and hold no ownership. Assigning beyond capacity asserts
// instead of silently truncating; callers validate user input before building
// a configuration.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>
#include <cstdint>

#include "utility/static_string.hpp"

namespace thermo::espidfcpp {

// Length limits from IEEE 802.11 (SSID ≤ 32 octets, PSK passphrase 8–63
// octets). `static_string` reserves the terminating NUL itself.
inline constexpr std::size_t kMaxSsidLength = 32;
inline constexpr std::size_t kMinPasswordLength = 8;
inline constexpr std::size_t kMaxPasswordLength = 63;

// Longest IPv4 dotted-quad text: "255.255.255.255" is 15 characters.
inline constexpr std::size_t kMaxIpv4TextLength = 15;
using Ipv4AddressText = utility::static_string<kMaxIpv4TextLength>;

// Formats four octets as dotted-quad text (e.g. "172.168.99.1").
//
// The octets are explicit because `esp_ip4_addr_t::addr` stores them in memory
// order: extracting them from a 32-bit value with shifts would be wrong on a
// little-endian target. `constexpr`, so callers can format at compile time, and
// written without a buffer or `snprintf`.
[[nodiscard]] constexpr Ipv4AddressText format_ipv4_address(
    std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d) noexcept
{
    Ipv4AddressText out;
    const std::uint8_t octets[4]{a, b, c, d};
    for (std::size_t i = 0; i < 4; ++i) {
        if (i != 0) {
            out.push_back('.');
        }
        std::uint8_t value = octets[i];
        if (value == 0) {
            out.push_back('0');
            continue;
        }
        // An octet is at most 255, so three digit slots suffice. The count
        // bound is explicit so the analyzer can see the write is in range.
        char digits[3]{};
        std::size_t count = 0;
        while (value != 0 && count < 3) {
            digits[count] = static_cast<char>('0' + value % 10);
            ++count;
            value = static_cast<std::uint8_t>(value / 10);
        }
        while (count > 0) {
            out.push_back(digits[--count]);
        }
    }
    return out;
}

enum class SsidVisibility : std::uint8_t { hidden = 0, visible };

enum class SsidPresence : std::uint8_t { absent = 0, present };

// The station's link state. `connecting` covers association, the WPA
// handshake, and DHCP; `connected` means an IPv4 address was acquired.
enum class StationStatus : std::uint8_t {
    down = 0,
    connecting,
    connected,
};

// One consistent view of the station link. `ip` and
// `received_signal_strength_indicator` are meaningful only while `status` is
// `connected`; `disconnect_reason` is meaningful only after a disconnect
// (`status == down`), and is the ESP-IDF `WIFI_REASON_*` code.
struct StationSnapshot {
    StationStatus status = StationStatus::down;
    Ipv4AddressText ip;
    std::int8_t received_signal_strength_indicator = 0;
    std::uint8_t disconnect_reason = 0;
};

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
    utility::static_string<kMaxSsidLength> ssid;
    utility::static_string<kMaxPasswordLength + 1> password;

    [[nodiscard]] constexpr SsidPresence ssid_presence() const noexcept
    {
        return ssid.empty() ? SsidPresence::absent : SsidPresence::present;
    }

    friend constexpr bool operator==(StationConfig const&,
                                     StationConfig const&) = default;
};

}  // namespace thermo::espidfcpp
