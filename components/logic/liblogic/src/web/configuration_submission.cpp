// Application of a posted configuration form (§5.1.1).
//
// Pure merge and parse logic: no NVS access and no ESP-IDF dependency, so the
// host tests exercise exactly what Configure mode runs.
#include "logic/web/configuration_submission.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <bitset>
#include <string_view>

#include <cstddef>
#include <cstdint>

#include "espidfcpp/wifi_types.hpp"
#include "logic/web/configuration_page.hpp"
#include "utility/static_string.hpp"

namespace thermo::logic::configuration_submission {
namespace {

using espidfcpp::HttpField;
using espidfcpp::HttpRequest;

constexpr char const* const kTag = "configuration_submission";

constexpr void add_error(ConfigurationErrors& errors, ConfigurationField field,
                         std::string_view message) noexcept
{
    // One message per field: `validate_configuration()` may repeat a parse
    // error, and the page only needs the first.
    for (const auto& error : errors) {
        if (error.field == field) {
            return;
        }
    }
    // One error per field and the field count matches the capacity, so
    // `try_push_back` cannot fail; its result is deliberately ignored.
    (void)errors.try_push_back(ConfigurationError{field, message});
}

template<std::size_t N>
constexpr void assign_text(thermo::utility::static_string<N>& destination,
                           std::string_view value, ConfigurationField field,
                           std::string_view message,
                           ConfigurationErrors& errors) noexcept
{
    // The form field is larger than some configuration fields, so a long value
    // must be reported rather than asserted on by `static_string`.
    if (value.size() > N) {
        add_error(errors, field, message);
        return;
    }
    destination.clear();
    destination.append(value.data(), value.size());
}

constexpr void apply_text(ConfigurationData& candidate,
                          ConfigurationField field, std::string_view value,
                          ConfigurationErrors& errors) noexcept
{
    auto& access_point = candidate.wifi_.access_point_;
    auto& station = candidate.wifi_.station_;
    auto& addressing = candidate.addressing_;
    auto& connectivity = candidate.connectivity_;
    switch (field) {
        case ConfigurationField::kAccessPointSsid:
            assign_text(access_point.ssid, value, field, kSsidMessage, errors);
            break;
        case ConfigurationField::kAccessPointPassword:
            assign_text(access_point.password, value, field, kPasswordMessage,
                        errors);
            break;
        case ConfigurationField::kStationSsid:
            assign_text(station.ssid, value, field, kStationSsidMessage,
                        errors);
            break;
        case ConfigurationField::kStationPassword:
            assign_text(station.password, value, field, kPasswordMessage,
                        errors);
            break;
        case ConfigurationField::kStaticIp:
            assign_text(addressing.static_ip_, value, field, kStaticIpMessage,
                        errors);
            break;
        case ConfigurationField::kStaticGateway:
            assign_text(addressing.static_gateway_, value, field,
                        kStaticGatewayMessage, errors);
            break;
        case ConfigurationField::kStaticNetmask:
            assign_text(addressing.static_netmask_, value, field,
                        kStaticNetmaskMessage, errors);
            break;
        case ConfigurationField::kStaticDns:
            assign_text(addressing.static_dns_, value, field, kStaticDnsMessage,
                        errors);
            break;
        case ConfigurationField::kNtpHost:
            assign_text(connectivity.ntp_host, value, field, kNtpHostMessage,
                        errors);
            break;
        case ConfigurationField::kDestination:
            assign_text(connectivity.destination, value, field,
                        kDestinationMessage, errors);
            break;
        case ConfigurationField::kAccessPointChannel:
        case ConfigurationField::kAccessPointVisibility:
        case ConfigurationField::kStaticIpEnabled:
        case ConfigurationField::kDhcpEnabled:
        case ConfigurationField::kPollInterval:
        case ConfigurationField::kAutoUpdate:
        case ConfigurationField::kSensorNames:
            // Not plain text inputs: handled by `apply_value` or the sensor
            // name parser, so unreachable here.
            break;
    }
}

constexpr void apply_value(ConfigurationData& candidate,
                           ConfigurationField field, std::string_view value,
                           ConfigurationErrors& errors) noexcept
{
    auto& access_point = candidate.wifi_.access_point_;
    auto& addressing = candidate.addressing_;
    switch (field) {
        case ConfigurationField::kStaticIpEnabled:
        case ConfigurationField::kDhcpEnabled:
        case ConfigurationField::kAutoUpdate: {
            bool enabled = false;
            if (value == "true") {
                enabled = true;
            } else if (value != "false") {
                add_error(errors, field, kBooleanMessage);
                return;
            }
            if (field == ConfigurationField::kStaticIpEnabled) {
                addressing.static_ip_enabled_ = enabled;
            } else if (field == ConfigurationField::kDhcpEnabled) {
                addressing.dhcp_enabled_ = enabled;
            } else {
                candidate.auto_update_ = enabled;
            }
            return;
        }
        case ConfigurationField::kAccessPointChannel: {
            const auto channel = espidfcpp::parse_int<std::uint8_t>(value);
            if (!channel) {
                add_error(errors, field, kChannelMessage);
                return;
            }
            access_point.channel = *channel;
            return;
        }
        case ConfigurationField::kAccessPointVisibility:
            if (value == "visible") {
                access_point.visibility = espidfcpp::SsidVisibility::visible;
            } else if (value == "hidden") {
                access_point.visibility = espidfcpp::SsidVisibility::hidden;
            } else {
                add_error(errors, field, kVisibilityMessage);
            }
            return;
        case ConfigurationField::kPollInterval: {
            const auto interval = espidfcpp::parse_int<std::uint32_t>(value);
            if (!interval) {
                add_error(errors, field, kPollIntervalMessage);
                return;
            }
            candidate.connectivity_.poll_interval_seconds = *interval;
            return;
        }
        case ConfigurationField::kAccessPointSsid:
        case ConfigurationField::kAccessPointPassword:
        case ConfigurationField::kStationSsid:
        case ConfigurationField::kStationPassword:
        case ConfigurationField::kStaticIp:
        case ConfigurationField::kStaticGateway:
        case ConfigurationField::kStaticNetmask:
        case ConfigurationField::kStaticDns:
        case ConfigurationField::kNtpHost:
        case ConfigurationField::kDestination:
            apply_text(candidate, field, value, errors);
            return;
        case ConfigurationField::kSensorNames:
            // Handled by the sensor name parser, not by the text fields.
            return;
    }
}

// Applies one `sensor_name_<ROMID>` field to the matching mapping. Returns
// false when the field itself is malformed (bad ROM ID suffix, unknown ROM ID,
// or the same ROM ID posted twice); a well-formed value that is too long adds
// an error and leaves the name unchanged.
bool apply_sensor_name(
    ConfigurationData& candidate, std::string_view name, std::string_view value,
    ConfigurationErrors& errors,
    std::bitset<espidfcpp::kMaxDs18b20Devices>& seen) noexcept
{
    const auto suffix =
        name.substr(configuration_page::kSensorNameFieldPrefix.size());
    const auto device_id = parse_device_id(suffix);
    if (!device_id) {
        return false;
    }

    auto& mappings = candidate.sensor_name_mappings_;
    for (std::size_t index = 0; index < mappings.size(); ++index) {
        if (mappings[index].device_id_ != *device_id) {
            continue;
        }
        if (seen[index]) {
            return false;
        }
        seen[index] = true;

        const std::string_view trimmed = trim_ascii_spaces(value);
        if (trimmed.size() > kSensorNameMaxLength) {
            add_error(errors, ConfigurationField::kSensorNames,
                      kSensorNameMessage);
            return true;
        }
        mappings[index].sensor_name_ =
            normalize_sensor_name(*device_id, trimmed);
        return true;
    }
    // A syntactically valid ROM ID that is not among the known sensors.
    return false;
}

}  // namespace

[[nodiscard]] ConfigurationSubmission apply_submission(
    ConfigurationData const& current, HttpRequest const& request) noexcept
{
    ConfigurationSubmission result;
    result.candidate = current;

    if (request.fields_truncated) {
        result.status = SubmissionStatus::kMalformed;
        return result;
    }

    std::bitset<kConfigurationFieldCount> seen;
    std::bitset<espidfcpp::kMaxDs18b20Devices> seen_sensor_fields;
    bool sensor_names_changed = false;
    for (const HttpField& field : request.fields) {
        const std::string_view name(field.name.c_str(), field.name.size());
        const std::string_view value = field.value;
        ESP_LOGD(kTag, "%.*s = %.*s", static_cast<int>(name.size()),
                 name.data(), static_cast<int>(value.size()), value.data());

        if (name.starts_with(configuration_page::kSensorNameFieldPrefix)) {
            if (!apply_sensor_name(result.candidate, name, value, result.errors,
                                   seen_sensor_fields)) {
                result.status = SubmissionStatus::kMalformed;
                return result;
            }
            if (!sensor_names_changed) {
                result.changed_fields.push_back(
                    ConfigurationField::kSensorNames);
                sensor_names_changed = true;
            }
            continue;
        }

        const auto parsed =
            configuration_page::configuration_field_from_name(name);
        if (!parsed) {
            result.status = SubmissionStatus::kMalformed;
            return result;
        }
        // `kSensorNames` is set by the `sensor_name_<ROMID>` rows above; a
        // direct post of the marker name is not a form field.
        if (*parsed == ConfigurationField::kSensorNames) {
            result.status = SubmissionStatus::kMalformed;
            return result;
        }

        const auto index = static_cast<std::size_t>(*parsed);
        if (seen[index]) {
            result.status = SubmissionStatus::kMalformed;
            return result;
        }
        seen[index] = true;

        result.changed_fields.push_back(*parsed);
        apply_value(result.candidate, *parsed, value, result.errors);
    }

    const auto validation = validate_configuration(result.candidate);
    for (const auto& error : validation.errors) {
        add_error(result.errors, error.field, error.message);
    }

    result.status = result.errors.empty() ? SubmissionStatus::kOk
                                          : SubmissionStatus::kInvalid;
    return result;
}

}  // namespace thermo::logic::configuration_submission
