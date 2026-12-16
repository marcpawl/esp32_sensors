// Persisted configuration data (§5).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop

// NOLINTEND

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "espidfcpp/ds18b20.hpp"
#include "espidfcpp/http_server.hpp"
#include "espidfcpp/http_server_types.hpp"
#include "espidfcpp/task.hpp"
#include "espidfcpp/wifi_types.hpp"
#include "utility/static_string.hpp"
#include "utility/static_vector.hpp"

namespace thermo::logic {

// Longest NTP host name the form and NVS accept.
inline constexpr std::size_t kMaxNtpHostLength = 64;

// Longest destination URL. Matches the form field the HTTP server accepts.
inline constexpr std::size_t kMaxDestinationLength = 1024;

inline constexpr char kDefaultNtpHost[] = "time.nrc.ca";

// Placeholder Sheets receiver URL. It is a valid URL but not a real
// deployment, so it doubles as the "not configured" marker the connectivity
// test and the config page can recognise.
inline constexpr char kDefaultDestination[] =
    "https://script.google.com/macros/s/DEPLOYMENT_ID/exec";

inline constexpr size_t kSensorNameMaxLength = 32;

// In UTF-8.
using SensorName = utility::static_string<kSensorNameMaxLength>;

struct SensorNameMapping {
    espidfcpp::OnewireDeviceId device_id_;
    SensorName sensor_name_;
};

using SensorNameMappings =
    utility::static_vector<SensorNameMapping, espidfcpp::kMaxDs18b20Devices>;

template<typename Container>
constexpr std::size_t max_size() noexcept
{
    return std::tuple_size_v<Container>;
}

// A ROM ID written as hex: 16 characters, uppercase, on-wire order (family
// byte first, CRC last). The spelling itself is
// `espidfcpp::format_device_id`; this alias keeps the length with
// the parsing helpers below.
inline constexpr std::size_t kOnewireDeviceIdHexLength =
    2 * max_size<espidfcpp::OnewireDeviceId>();
using OnewireDeviceIdText = espidfcpp::OnewireDeviceIdText;

// Parses exactly 16 hex characters, upper or lower case. Returns `std::nullopt`
// for any other length or for a non-hex character.
[[nodiscard]] std::optional<espidfcpp::OnewireDeviceId> parse_device_id(
    std::string_view text) noexcept;

// The four octets of an IPv4 address, in wire order (first octet first).
inline constexpr std::size_t kIpv4OctetCount = 4;
using Ipv4Octets = std::array<std::uint8_t, kIpv4OctetCount>;

// Parses a strict IPv4 dotted quad: exactly four decimal octets of 0-255
// separated by '.'. Signs, spaces, empty octets, and leading zeros other than
// a lone "0" are rejected. IPv6 is deliberately out of scope.
[[nodiscard]] constexpr std::optional<Ipv4Octets> parse_ipv4_address(
    std::string_view text) noexcept
{
    if (text.empty() || text.size() > espidfcpp::kMaxIpv4TextLength) {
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

// Removes leading and trailing ASCII spaces (0x20), and nothing else.
[[nodiscard]] std::string_view trim_ascii_spaces(
    std::string_view text) noexcept;

// The mapping's name with surrounding spaces trimmed. A blank name becomes the
// mapping's ROM ID text.
[[nodiscard]] SensorName effective_sensor_name(
    SensorNameMapping const& mapping) noexcept;

// Trims `value`; a blank value becomes the ROM ID text.
// Precondition: the trimmed value is at most `kSensorNameMaxLength` bytes.
[[nodiscard]] SensorName normalize_sensor_name(
    espidfcpp::OnewireDeviceId const& device_id,
    std::string_view value) noexcept;

struct ConfigurationData {
    using AccessPoint = espidfcpp::AccessPointConfig;
    using Station = espidfcpp::StationConfig;

    struct WiFi {
        AccessPoint access_point_;
        Station station_;
    } wifi_;

    // Addressing choice for the station. The toggles are independent: both
    // off means "no station" even when a station SSID is stored.
    struct Addressing {
        bool static_ip_enabled_ = false;
        bool dhcp_enabled_ = true;
        espidfcpp::Ipv4AddressText static_ip_;
        espidfcpp::Ipv4AddressText static_gateway_;
        espidfcpp::Ipv4AddressText static_netmask_;
        espidfcpp::Ipv4AddressText static_dns_;
    } addressing_;

    // Connectivity targets used by the test button and, later, RUN-mode
    // uploads and time sync.
    struct Connectivity {
        utility::static_string<kMaxNtpHostLength> ntp_host{kDefaultNtpHost};
        utility::static_string<kMaxDestinationLength> destination{
            kDefaultDestination};
    } connectivity_;

    SensorNameMappings sensor_name_mappings_;
};

// The persisted, editable fields in page order. The config page, the
// submission parser, and the NVS writer all key their per-field data off this
// enum.
enum class ConfigurationField : std::uint8_t {
    kAccessPointSsid,
    kAccessPointPassword,
    kAccessPointChannel,
    kAccessPointVisibility,
    kStationSsid,
    kStationPassword,
    kStaticIpEnabled,
    kDhcpEnabled,
    kStaticIp,
    kStaticGateway,
    kStaticNetmask,
    kStaticDns,
    kNtpHost,
    kDestination,
    // Marker for the sensor name mappings, which are stored as one NVS blob.
    kSensorNames,
};

// Number of values in `ConfigurationField`.
inline constexpr std::size_t kConfigurationFieldCount = 15;

// A set of fields, at most one entry per field.
using ConfigurationFields =
    thermo::utility::static_vector<ConfigurationField,
                                   kConfigurationFieldCount>;

// Number of clients the SoftAP serves. Configure mode is deliberately limited
// to one client: the HTTP server handles one request at a time, and the config
// page reads and rewrites one configuration.
inline constexpr std::uint8_t kAccessPointClientLimit = 1;

[[nodiscard]] ConfigurationData read_configuration_data() noexcept;

// Writes every field.
void write_configuration_data(const ConfigurationData& data) noexcept;

// Writes only `fields`, leaving every other NVS key untouched. The config page
// posts only changed fields, so its save path uses this overload.
void write_configuration_fields(const ConfigurationData& data,
                                const ConfigurationFields& fields) noexcept;

}  // namespace thermo::logic
