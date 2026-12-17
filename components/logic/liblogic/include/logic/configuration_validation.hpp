// Validation rules for the persisted configuration (§5.1.1).
//
// Part of the `liblogic` component: deciding whether a candidate
// `ConfigurationData` may be written to NVS is application behaviour, and it is
// pure (no I/O, no ESP-IDF), so the config page and the host tests share one
// implementation.
//
// A validator returns one entry per rejected field, with a message that has
// static storage duration (the renderer copies it into the page). Validation is
// strict: any rejected field means the whole candidate is invalid.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "logic/configuration_data.hpp"
#include "utility/static_vector.hpp"

namespace thermo::logic {

// Field ranges shared with the config page, so the HTML limits and the server
// rules cannot drift apart.
inline constexpr std::uint8_t kMinWifiChannel = 1;
inline constexpr std::uint8_t kMaxWifiChannel = 13;

// The messages the validator (and the submission parser, for a value it cannot
// even represent) attach to a rejected field.
inline constexpr std::string_view kSsidMessage = "SSID must be 1-32 characters";
inline constexpr std::string_view kStationSsidMessage =
    "Station SSID must be at most 32 characters";
inline constexpr std::string_view kPasswordMessage =
    "Password must be 8-63 characters";
inline constexpr std::string_view kChannelMessage = "Channel must be 1-13";
inline constexpr std::string_view kVisibilityMessage =
    "Visibility must be visible or hidden";
inline constexpr std::string_view kBooleanMessage = "Must be true or false";
inline constexpr std::string_view kStaticIpMessage =
    "Static IP must be a dotted-quad IPv4 address";
inline constexpr std::string_view kStaticGatewayMessage =
    "Gateway must be a dotted-quad IPv4 address";
inline constexpr std::string_view kStaticNetmaskMessage =
    "Netmask must be a dotted-quad IPv4 address";
inline constexpr std::string_view kStaticDnsMessage =
    "DNS server must be a dotted-quad IPv4 address";
inline constexpr std::string_view kNtpHostMessage =
    "NTP host must be 1-64 characters without spaces or ':'";
inline constexpr std::string_view kDestinationMessage =
    "Destination must be a Google Apps Script /exec URL";
inline constexpr std::string_view kPollIntervalMessage =
    "Polling interval must be one of the allowed choices";
inline constexpr std::string_view kSensorNameMessage =
    "Sensor names must be printable ASCII, at most 32 characters";
inline constexpr std::string_view kSensorNameDuplicateMessage =
    "Sensor names must be unique";

// The editable configuration fields, in page order. The form renderer and the
// submission parser both key their per-field data off this enum.
// (`ConfigurationField` and `kConfigurationFieldCount` are defined next to the
// data they describe, in `configuration_data.hpp`.)

// One rejected field. `message` is a string literal, so it outlives the result.
struct ConfigurationError {
    ConfigurationField field;
    std::string_view message;
};

// At most one error per field, so the result never allocates.
using ConfigurationErrors =
    thermo::utility::static_vector<ConfigurationError,
                                   kConfigurationFieldCount>;

struct ConfigurationValidationResult {
    ConfigurationErrors errors{};

    [[nodiscard]] bool ok() const noexcept { return errors.empty(); }
};

namespace detail {

[[nodiscard]] constexpr bool visible(espidfcpp::SsidVisibility value) noexcept
{
    return value == espidfcpp::SsidVisibility::visible ||
           value == espidfcpp::SsidVisibility::hidden;
}

constexpr void add_error(ConfigurationErrors& errors, ConfigurationField field,
                         std::string_view message) noexcept
{
    // One error per field and no more entries than fields, so this cannot
    // overflow; `try_push_back` keeps that explicit rather than asserting.
    // The result is deliberately ignored for the same reason.
    (void)errors.try_push_back(ConfigurationError{field, message});
}

[[nodiscard]] constexpr bool has_space_or_control(
    std::string_view text) noexcept
{
    return std::ranges::any_of(text, [](char c) noexcept {
        const auto byte = static_cast<unsigned char>(c);
        return byte <= 0x20U || byte == 0x7FU;
    });
}

[[nodiscard]] constexpr bool valid_ntp_host(std::string_view host) noexcept
{
    if (host.empty() || has_space_or_control(host)) {
        return false;
    }
    return std::ranges::none_of(host, [](char c) noexcept {
        return c == ':' || c == '/' || c == '\\';
    });
}

// An empty destination means "not configured". A non-empty one must be the
// Apps Script web-app receiver the device posts samples to. A query or
// fragment suffix is tolerated: the config page trims it in the browser, and a
// messy value that already reached NVS must not block a save of another field.
[[nodiscard]] constexpr bool valid_destination(std::string_view url) noexcept
{
    if (url.empty()) {
        return true;
    }
    if (has_space_or_control(url)) {
        return false;
    }

    constexpr std::string_view kScheme = "https://";
    constexpr std::string_view kHost = "script.google.com";
    if (url.substr(0, kScheme.size()) != kScheme) {
        return false;
    }
    std::string_view path = url.substr(kScheme.size());
    if (path.size() < kHost.size() || path.substr(0, kHost.size()) != kHost) {
        return false;
    }
    path.remove_prefix(kHost.size());
    if (path.empty() || path.front() != '/') {
        return false;
    }

    const std::size_t suffix = path.find_first_of("?#");
    if (suffix != std::string_view::npos) {
        path = path.substr(0, suffix);
    }
    return path.ends_with("/exec");
}

[[nodiscard]] constexpr std::string_view text_of(auto const& value) noexcept
{
    return std::string_view(value.data(), value.size());
}

[[nodiscard]] constexpr bool printable_ascii(std::string_view text) noexcept
{
    return std::ranges::all_of(text, [](char c) noexcept {
        const auto byte = static_cast<unsigned char>(c);
        return byte >= 0x20U && byte <= 0x7EU;
    });
}

[[nodiscard]] constexpr char ascii_lower(char c) noexcept
{
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c - 'A' + 'a');
    }
    return c;
}

// Names are compared case-insensitively: "Garage" and "GARAGE" collide.
[[nodiscard]] constexpr bool equals_ignore_ascii_case(
    std::string_view left, std::string_view right) noexcept
{
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t index = 0; index < left.size(); ++index) {
        if (ascii_lower(left[index]) != ascii_lower(right[index])) {
            return false;
        }
    }
    return true;
}

}  // namespace detail

// Validates every editable field of `data`.
//
// Rules (§5.1.1 and IEEE 802.11):
//   * AP SSID: 1-32 characters;
//   * AP password: 8-63 characters;
//   * channel: 1-13;
//   * visibility: one of the two enumerated values;
//   * station SSID: 0-32 characters (empty means "no station");
//   * station password: 8-63 characters, or empty when the station SSID is
//     empty (the password is then optional);
//   * static addressing: when static IP is enabled, all four addresses must be
//     valid dotted-quad IPv4 text; when it is off, stale values are ignored;
//   * NTP host: 1-64 characters, no spaces or ':' (the SNTP port is fixed);
//   * destination: empty ("not configured"), or an
//     `https://script.google.com/.../exec` Apps Script URL, with no spaces or
//     control characters;
//   * sensor names: printable ASCII after trimming, at most 32 characters, and
//     unique case-insensitively (a blank name means the ROM ID).
//
// Unrepresentable values (longer than a field's capacity) cannot reach this
// function: `static_string` asserts on assignment instead.
[[nodiscard]] constexpr ConfigurationValidationResult validate_configuration(
    ConfigurationData const& data) noexcept
{
    ConfigurationValidationResult result;

    const auto& access_point = data.wifi_.access_point_;
    if (access_point.ssid.empty()) {
        detail::add_error(result.errors, ConfigurationField::kAccessPointSsid,
                          kSsidMessage);
    }
    if (access_point.password.size() < espidfcpp::kMinPasswordLength ||
        access_point.password.size() > espidfcpp::kMaxPasswordLength) {
        detail::add_error(result.errors,
                          ConfigurationField::kAccessPointPassword,
                          kPasswordMessage);
    }
    if (access_point.channel < kMinWifiChannel ||
        access_point.channel > kMaxWifiChannel) {
        detail::add_error(result.errors,
                          ConfigurationField::kAccessPointChannel,
                          kChannelMessage);
    }
    if (!detail::visible(access_point.visibility)) {
        detail::add_error(result.errors,
                          ConfigurationField::kAccessPointVisibility,
                          kVisibilityMessage);
    }

    const auto& station = data.wifi_.station_;
    if (station.ssid.size() > espidfcpp::kMaxSsidLength) {
        detail::add_error(result.errors, ConfigurationField::kStationSsid,
                          kStationSsidMessage);
    }
    // An empty SSID means "no station", so the password is optional. A
    // configured station (or a non-empty password left behind) must still be a
    // valid WPA2 passphrase.
    if (!station.ssid.empty() || !station.password.empty()) {
        if (station.password.size() < espidfcpp::kMinPasswordLength ||
            station.password.size() > espidfcpp::kMaxPasswordLength) {
            detail::add_error(result.errors,
                              ConfigurationField::kStationPassword,
                              kPasswordMessage);
        }
    }

    // The static addresses are required only while static addressing is on;
    // values left over from an earlier static setup must not block DHCP mode.
    const auto& addressing = data.addressing_;
    if (addressing.static_ip_enabled_) {
        if (!parse_ipv4_address(detail::text_of(addressing.static_ip_))) {
            detail::add_error(result.errors, ConfigurationField::kStaticIp,
                              kStaticIpMessage);
        }
        if (!parse_ipv4_address(detail::text_of(addressing.static_gateway_))) {
            detail::add_error(result.errors, ConfigurationField::kStaticGateway,
                              kStaticGatewayMessage);
        }
        if (!parse_ipv4_address(detail::text_of(addressing.static_netmask_))) {
            detail::add_error(result.errors, ConfigurationField::kStaticNetmask,
                              kStaticNetmaskMessage);
        }
        if (!parse_ipv4_address(detail::text_of(addressing.static_dns_))) {
            detail::add_error(result.errors, ConfigurationField::kStaticDns,
                              kStaticDnsMessage);
        }
    }

    const auto& connectivity = data.connectivity_;
    if (!detail::valid_ntp_host(detail::text_of(connectivity.ntp_host))) {
        detail::add_error(result.errors, ConfigurationField::kNtpHost,
                          kNtpHostMessage);
    }
    if (!detail::valid_destination(detail::text_of(connectivity.destination))) {
        detail::add_error(result.errors, ConfigurationField::kDestination,
                          kDestinationMessage);
    }
    if (!is_valid_poll_interval(connectivity.poll_interval_seconds)) {
        detail::add_error(result.errors, ConfigurationField::kPollInterval,
                          kPollIntervalMessage);
    }

    // Sensor names are user-visible payload keys, so they must survive JSON and
    // HTML escaping: trim, default a blank name to the ROM ID, then require
    // printable ASCII and a unique name. Every mapping reports through the one
    // `kSensorNames` field, and `add_error` keeps the first message for it.
    const auto& mappings = data.sensor_name_mappings_;
    for (std::size_t index = 0; index < mappings.size(); ++index) {
        const SensorName name = effective_sensor_name(mappings[index]);
        const std::string_view text = detail::text_of(name);
        if (!detail::printable_ascii(text)) {
            detail::add_error(result.errors, ConfigurationField::kSensorNames,
                              kSensorNameMessage);
        }
        for (std::size_t earlier = 0; earlier < index; ++earlier) {
            const SensorName other = effective_sensor_name(mappings[earlier]);
            if (detail::equals_ignore_ascii_case(text,
                                                 detail::text_of(other))) {
                detail::add_error(result.errors,
                                  ConfigurationField::kSensorNames,
                                  kSensorNameDuplicateMessage);
                break;
            }
        }
    }

    return result;
}

}  // namespace thermo::logic
