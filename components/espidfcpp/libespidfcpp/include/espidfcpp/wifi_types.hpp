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

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "utility/static_string.hpp"
#include "utility/to_string.hpp"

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
// built from the shared decimal helper rather than a local digit loop.
[[nodiscard]] constexpr Ipv4AddressText format_ipv4_address(
    std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d) noexcept
{
    Ipv4AddressText out;
    const std::uint8_t octets[4]{a, b, c, d};
    for (std::size_t i = 0; i < 4; ++i) {
        if (i != 0) {
            out.push_back('.');
        }
        utility::append_uint(out, octets[i]);
    }
    return out;
}

// The four octets of an IPv4 address, in wire order (first octet first).
inline constexpr std::size_t kIpv4OctetCount = 4;
using Ipv4Octets = std::array<std::uint8_t, kIpv4OctetCount>;

// Parses a strict IPv4 dotted quad: exactly four decimal octets of 0-255
// separated by '.'. Signs, spaces, empty octets, and leading zeros other than
// a lone "0" are rejected. IPv6 is deliberately out of scope.
[[nodiscard]] constexpr std::optional<Ipv4Octets> parse_ipv4_address(
    std::string_view text) noexcept
{
    if (text.empty() || text.size() > kMaxIpv4TextLength) {
        return std::nullopt;
    }

    Ipv4Octets octets{};
    std::size_t position = 0;
    for (std::size_t octet = 0; octet < kIpv4OctetCount; ++octet) {
        if (octet != 0) {
            if (position >= text.size() || text[position] != '.') {
                return std::nullopt;
            }
            ++position;
        }

        const std::size_t start = position;
        unsigned int value = 0;
        while (position < text.size() && text[position] >= '0' &&
               text[position] <= '9') {
            value =
                value * 10U + static_cast<unsigned int>(text[position] - '0');
            ++position;
            if (position - start > 3) {
                return std::nullopt;
            }
        }

        const std::size_t digits = position - start;
        if (digits == 0 || (digits > 1 && text[start] == '0') || value > 255U) {
            return std::nullopt;
        }
        octets[octet] = static_cast<std::uint8_t>(value);
    }

    if (position != text.size()) {
        return std::nullopt;
    }
    return octets;
}

// IEEE 802.11 BSSID: six octets.
inline constexpr std::size_t kBssidLength = 6;
using Bssid = std::array<std::uint8_t, kBssidLength>;

// A previously learned access point. An invalid cache meaning "full scan" is
// the default; a valid entry restricts the station's target AP to `bssid`.
struct CachedAp {
    Bssid bssid{};
    std::uint8_t channel = 0;
    bool valid = false;

    friend constexpr bool operator==(CachedAp const&,
                                     CachedAp const&) = default;
};

enum class AddressingMode : std::uint8_t { dhcp = 0, static_ip };

// How the station obtains its IPv4 address. The static addresses are dotted
// quad text; they are parsed when the radio applies them.
struct StationAddressing {
    AddressingMode mode = AddressingMode::dhcp;
    Ipv4AddressText ip;
    Ipv4AddressText gateway;
    Ipv4AddressText netmask;
    Ipv4AddressText dns;

    friend constexpr bool operator==(StationAddressing const&,
                                     StationAddressing const&) = default;
};

enum class SsidVisibility : std::uint8_t { hidden = 0, visible };

enum class SsidPresence : std::uint8_t { absent = 0, present };

// The station's link state. `connecting` covers association, the WPA
// handshake, and DHCP; `connected` means an IPv4 address was acquired.
enum class StationStatus : std::uint8_t {
    down = 0,
    connecting,
    connected,
};

// ESP-IDF's `WIFI_REASON_NO_AP_FOUND` disconnect reason.
inline constexpr std::uint8_t kDisconnectReasonNoApFound = 201;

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
    CachedAp cached_ap{};
    StationAddressing addressing{};

    [[nodiscard]] constexpr SsidPresence ssid_presence() const noexcept
    {
        return ssid.empty() ? SsidPresence::absent : SsidPresence::present;
    }

    friend constexpr bool operator==(StationConfig const&,
                                     StationConfig const&) = default;
};

}  // namespace thermo::espidfcpp
