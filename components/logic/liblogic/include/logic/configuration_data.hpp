// Persisted configuration data (§5).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop

// NOLINTEND

#include <algorithm>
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

struct PollIntervalChoice {
    std::uint32_t seconds;
    std::string_view label;
};

inline constexpr std::array<PollIntervalChoice, 10> kPollIntervalChoices{{
    {600, "10 minutes"},
    {900, "15 minutes"},
    {1200, "20 minutes"},
    {1800, "30 minutes"},
    {3600, "1 hour"},
    {7200, "2 hours"},
    {14400, "4 hours"},
    {21600, "6 hours"},
    {28800, "8 hours"},
    {86400, "1 day"},
}};

inline constexpr std::uint32_t kDefaultPollIntervalSeconds = 3600;

[[nodiscard]] constexpr bool is_valid_poll_interval(
    std::uint32_t seconds) noexcept
{
    return std::ranges::any_of(kPollIntervalChoices,
                               [seconds](PollIntervalChoice const& choice) {
                                   return choice.seconds == seconds;
                               });
}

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
inline constexpr std::size_t kIpv4OctetCount = espidfcpp::kIpv4OctetCount;
using Ipv4Octets = espidfcpp::Ipv4Octets;

// Parses a strict IPv4 dotted quad; see `espidfcpp::parse_ipv4_address`.
[[nodiscard]] constexpr std::optional<Ipv4Octets> parse_ipv4_address(
    std::string_view text) noexcept
{
    return espidfcpp::parse_ipv4_address(text);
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
        std::uint32_t poll_interval_seconds{kDefaultPollIntervalSeconds};
    } connectivity_;

    // When true, a successful readings POST that reports a newer release
    // triggers the OTA engine during the same wake cycle.
    bool auto_update_ = false;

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
    kPollInterval,
    kAutoUpdate,
    // Marker for the sensor name mappings, which are stored as one NVS blob.
    kSensorNames,
};

// Number of values in `ConfigurationField`.
inline constexpr std::size_t kConfigurationFieldCount = 17;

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
