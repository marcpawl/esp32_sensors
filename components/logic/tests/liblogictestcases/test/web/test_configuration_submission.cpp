// Tests for applying a posted configuration form (§5.1.1).
//
// The page posts only changed fields, so the cases focus on the merge: absent
// fields keep their current values, present fields replace them, and a bad
// value rejects the whole candidate without touching the field it names.
#include "logic/web/configuration_submission.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

#include <cstddef>
#include <cstdint>

#include "espidfcpp/http_server_types.hpp"
#include "espidfcpp/wifi_types.hpp"
#include "logic/configuration_data.hpp"
#include "logic/configuration_validation.hpp"
#include "unity.h"

namespace {

using thermo::espidfcpp::HttpField;
using thermo::espidfcpp::HttpRequest;
using thermo::espidfcpp::SsidVisibility;
using thermo::logic::ConfigurationData;
using thermo::logic::ConfigurationField;
using thermo::logic::ConfigurationValidationResult;
using thermo::logic::configuration_submission::apply_submission;
using thermo::logic::configuration_submission::ConfigurationSubmission;
using thermo::logic::configuration_submission::SubmissionStatus;

ConfigurationData make_current()
{
    ConfigurationData data;
    data.wifi_.access_point_.ssid = "Thermo";
    data.wifi_.access_point_.password = "thermo12";
    data.wifi_.access_point_.channel = 6;
    data.wifi_.access_point_.visibility = SsidVisibility::visible;
    data.wifi_.station_.ssid = "OfficeWiFi";
    data.wifi_.station_.password = "station12";
    return data;
}

HttpRequest request_with(
    std::initializer_list<std::pair<const char*, const char*>> fields)
{
    HttpRequest request;
    for (const auto& [name, value] : fields) {
        HttpField field;
        field.name.assign(name);
        field.value = value;
        request.fields.push_back(field);
    }
    return request;
}

bool same_config(ConfigurationData const& lhs, ConfigurationData const& rhs)
{
    const auto& a = lhs.wifi_.access_point_;
    const auto& b = rhs.wifi_.access_point_;
    const auto& s = lhs.wifi_.station_;
    const auto& t = rhs.wifi_.station_;
    return a.ssid == b.ssid && a.password == b.password &&
           a.channel == b.channel && a.max_connections == b.max_connections &&
           a.visibility == b.visibility && s.ssid == t.ssid &&
           s.password == t.password &&
           lhs.addressing_.static_ip_enabled_ ==
               rhs.addressing_.static_ip_enabled_ &&
           lhs.addressing_.dhcp_enabled_ == rhs.addressing_.dhcp_enabled_ &&
           lhs.addressing_.static_ip_ == rhs.addressing_.static_ip_ &&
           lhs.addressing_.static_gateway_ == rhs.addressing_.static_gateway_ &&
           lhs.addressing_.static_netmask_ == rhs.addressing_.static_netmask_ &&
           lhs.addressing_.static_dns_ == rhs.addressing_.static_dns_ &&
           lhs.connectivity_.ntp_host == rhs.connectivity_.ntp_host &&
           lhs.connectivity_.destination == rhs.connectivity_.destination &&
           lhs.connectivity_.poll_interval_seconds ==
               rhs.connectivity_.poll_interval_seconds &&
           lhs.auto_update_ == rhs.auto_update_;
}

bool has_error(ConfigurationSubmission const& submission,
               ConfigurationField field)
{
    for (const auto& error : submission.errors) {
        if (error.field == field) {
            return true;
        }
    }
    return false;
}

bool has_changed(ConfigurationSubmission const& submission,
                 ConfigurationField field)
{
    for (const auto changed : submission.changed_fields) {
        if (changed == field) {
            return true;
        }
    }
    return false;
}

}  // namespace

// --- Merging -----------------------------------------------------------------

TEST_CASE("configuration submission: an empty request keeps the config",
          "[configuration_submission]")
{
    const auto current = make_current();
    const auto result = apply_submission(current, request_with({}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_TRUE(same_config(current, result.candidate));
}

TEST_CASE("configuration submission: only the posted field changes",
          "[configuration_submission]")
{
    const auto current = make_current();
    const auto result =
        apply_submission(current, request_with({{"ap_channel", "3"}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_EQUAL_UINT8(3, result.candidate.wifi_.access_point_.channel);
    TEST_ASSERT_EQUAL_STRING(current.wifi_.access_point_.ssid.c_str(),
                             result.candidate.wifi_.access_point_.ssid.c_str());
    TEST_ASSERT_EQUAL_STRING(current.wifi_.station_.password.c_str(),
                             result.candidate.wifi_.station_.password.c_str());
}

TEST_CASE("configuration submission: every field can be replaced",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current(), request_with({{"ap_ssid", "NewThermo"},
                                      {"ap_password", "newpass12"},
                                      {"ap_channel", "11"},
                                      {"ap_visibility", "hidden"},
                                      {"sta_ssid", "HomeWiFi"},
                                      {"sta_password", "homepass1"}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_EQUAL_STRING("NewThermo",
                             result.candidate.wifi_.access_point_.ssid.c_str());
    TEST_ASSERT_EQUAL_STRING(
        "newpass12", result.candidate.wifi_.access_point_.password.c_str());
    TEST_ASSERT_EQUAL_UINT8(11, result.candidate.wifi_.access_point_.channel);
    TEST_ASSERT_TRUE(result.candidate.wifi_.access_point_.visibility ==
                     SsidVisibility::hidden);
    TEST_ASSERT_EQUAL_STRING("HomeWiFi",
                             result.candidate.wifi_.station_.ssid.c_str());
    TEST_ASSERT_EQUAL_STRING("homepass1",
                             result.candidate.wifi_.station_.password.c_str());
}

TEST_CASE(
    "configuration submission: clearing the station SSID keeps its password",
    "[configuration_submission]")
{
    const auto result =
        apply_submission(make_current(), request_with({{"sta_ssid", ""}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_TRUE(result.candidate.wifi_.station_.ssid.empty());
    TEST_ASSERT_EQUAL_STRING("station12",
                             result.candidate.wifi_.station_.password.c_str());
}

TEST_CASE("configuration submission: the connectivity targets are replaced",
          "[configuration_submission]")
{
    const auto current = make_current();
    const auto result = apply_submission(
        current,
        request_with({{"ntp_host", "pool.example.org"},
                      {"dest_url",
                       "https://script.google.com/macros/s/RECEIVER/exec"}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_TRUE(has_changed(result, ConfigurationField::kNtpHost));
    TEST_ASSERT_TRUE(has_changed(result, ConfigurationField::kDestination));
    TEST_ASSERT_EQUAL_STRING("pool.example.org",
                             result.candidate.connectivity_.ntp_host.c_str());
    TEST_ASSERT_EQUAL_STRING(
        "https://script.google.com/macros/s/RECEIVER/exec",
        result.candidate.connectivity_.destination.c_str());
    TEST_ASSERT_EQUAL_STRING(current.wifi_.access_point_.ssid.c_str(),
                             result.candidate.wifi_.access_point_.ssid.c_str());
}

TEST_CASE("configuration submission: every polling interval choice is accepted",
          "[configuration_submission]")
{
    for (const auto& choice : thermo::logic::kPollIntervalChoices) {
        const std::string value = std::to_string(choice.seconds);
        const auto result = apply_submission(
            make_current(), request_with({{"interval_s", value.c_str()}}));
        TEST_ASSERT_TRUE(result.ok());
        TEST_ASSERT_TRUE(
            has_changed(result, ConfigurationField::kPollInterval));
        TEST_ASSERT_EQUAL_UINT32(
            choice.seconds,
            result.candidate.connectivity_.poll_interval_seconds);
    }
}

TEST_CASE(
    "configuration submission: an absent polling interval keeps its value",
    "[configuration_submission]")
{
    auto current = make_current();
    current.connectivity_.poll_interval_seconds = 7200;
    const auto result = apply_submission(
        current, request_with({{"ntp_host", "pool.example.org"}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_EQUAL_UINT32(
        7200, result.candidate.connectivity_.poll_interval_seconds);
    TEST_ASSERT_FALSE(has_changed(result, ConfigurationField::kPollInterval));
}

TEST_CASE("configuration submission: an invalid polling interval is rejected",
          "[configuration_submission]")
{
    auto current = make_current();
    current.connectivity_.poll_interval_seconds = 1800;
    for (char const* const rejected :
         {"", "abc", "-600", "99999999999999999999", "601"}) {
        const auto result =
            apply_submission(current, request_with({{"interval_s", rejected}}));
        TEST_ASSERT_FALSE(result.ok());
        TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kPollInterval));
    }

    for (char const* const unparsed :
         {"", "abc", "-600", "99999999999999999999"}) {
        const auto result =
            apply_submission(current, request_with({{"interval_s", unparsed}}));
        TEST_ASSERT_EQUAL_UINT32(
            1800, result.candidate.connectivity_.poll_interval_seconds);
    }
}

TEST_CASE(
    "configuration submission: every defined field is accepted at its maximum",
    "[configuration_submission]")
{
    const auto current = make_current();
    const std::string ap_ssid(current.wifi_.access_point_.ssid.capacity(), 'a');
    const std::string ap_password(thermo::espidfcpp::kMaxPasswordLength, 'p');
    const std::string sta_ssid(current.wifi_.station_.ssid.capacity(), 's');
    const std::string sta_password(thermo::espidfcpp::kMaxPasswordLength, 't');
    const std::string ntp_host(current.connectivity_.ntp_host.capacity(), 'n');
    // A maximum-length Sheets receiver URL: the prefix and `/exec` suffix
    // fill the capacity exactly.
    constexpr std::string_view kPrefix = "https://script.google.com/macros/s/";
    constexpr std::string_view kSuffix = "/exec";
    const std::size_t fill = current.connectivity_.destination.capacity() -
                             kPrefix.size() - kSuffix.size();
    const std::string destination =
        std::string(kPrefix) + std::string(fill, 'd') + std::string(kSuffix);

    const auto result = apply_submission(
        current, request_with({{"ap_ssid", ap_ssid.c_str()},
                               {"ap_password", ap_password.c_str()},
                               {"ap_channel", "13"},
                               {"ap_visibility", "hidden"},
                               {"sta_ssid", sta_ssid.c_str()},
                               {"sta_password", sta_password.c_str()},
                               {"ntp_host", ntp_host.c_str()},
                               {"dest_url", destination.c_str()}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_EQUAL_UINT(current.wifi_.access_point_.ssid.capacity(),
                           result.candidate.wifi_.access_point_.ssid.size());
    TEST_ASSERT_EQUAL_UINT(
        thermo::espidfcpp::kMaxPasswordLength,
        result.candidate.wifi_.access_point_.password.size());
    TEST_ASSERT_EQUAL_UINT8(13, result.candidate.wifi_.access_point_.channel);
    TEST_ASSERT_TRUE(result.candidate.wifi_.access_point_.visibility ==
                     SsidVisibility::hidden);
    TEST_ASSERT_EQUAL_UINT(current.wifi_.station_.ssid.capacity(),
                           result.candidate.wifi_.station_.ssid.size());
    TEST_ASSERT_EQUAL_UINT(thermo::espidfcpp::kMaxPasswordLength,
                           result.candidate.wifi_.station_.password.size());
    TEST_ASSERT_EQUAL_UINT(current.connectivity_.ntp_host.capacity(),
                           result.candidate.connectivity_.ntp_host.size());
    TEST_ASSERT_EQUAL_UINT(current.connectivity_.destination.capacity(),
                           result.candidate.connectivity_.destination.size());
}

TEST_CASE("configuration submission: addressing fields round trip",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current(), request_with({{"static_enabled", "true"},
                                      {"dhcp_enabled", "false"},
                                      {"static_ip", "192.168.1.50"},
                                      {"static_gateway", "192.168.1.1"},
                                      {"static_netmask", "255.255.255.0"},
                                      {"static_dns", "8.8.8.8"}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_TRUE(result.candidate.addressing_.static_ip_enabled_);
    TEST_ASSERT_FALSE(result.candidate.addressing_.dhcp_enabled_);
    TEST_ASSERT_EQUAL_STRING("192.168.1.50",
                             result.candidate.addressing_.static_ip_.c_str());
    TEST_ASSERT_EQUAL_STRING(
        "192.168.1.1", result.candidate.addressing_.static_gateway_.c_str());
    TEST_ASSERT_EQUAL_STRING(
        "255.255.255.0", result.candidate.addressing_.static_netmask_.c_str());
    TEST_ASSERT_EQUAL_STRING("8.8.8.8",
                             result.candidate.addressing_.static_dns_.c_str());
    TEST_ASSERT_TRUE(has_changed(result, ConfigurationField::kStaticIpEnabled));
    TEST_ASSERT_TRUE(has_changed(result, ConfigurationField::kDhcpEnabled));
    TEST_ASSERT_TRUE(has_changed(result, ConfigurationField::kStaticIp));
    TEST_ASSERT_TRUE(has_changed(result, ConfigurationField::kStaticGateway));
    TEST_ASSERT_TRUE(has_changed(result, ConfigurationField::kStaticNetmask));
    TEST_ASSERT_TRUE(has_changed(result, ConfigurationField::kStaticDns));
}

TEST_CASE("configuration submission: both toggles off is accepted",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current(),
        request_with({{"static_enabled", "false"}, {"dhcp_enabled", "false"}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_FALSE(result.candidate.addressing_.static_ip_enabled_);
    TEST_ASSERT_FALSE(result.candidate.addressing_.dhcp_enabled_);
}

TEST_CASE("configuration submission: a non-boolean toggle is rejected",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current(), request_with({{"static_enabled", "on"}}));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kStaticIpEnabled));
}

TEST_CASE("configuration submission: automatic updates round trip",
          "[configuration_submission]")
{
    const auto enabled = apply_submission(
        make_current(), request_with({{"auto_update", "true"}}));
    TEST_ASSERT_TRUE(enabled.ok());
    TEST_ASSERT_TRUE(enabled.candidate.auto_update_);
    TEST_ASSERT_TRUE(has_changed(enabled, ConfigurationField::kAutoUpdate));

    auto current = make_current();
    current.auto_update_ = true;
    const auto disabled =
        apply_submission(current, request_with({{"auto_update", "false"}}));
    TEST_ASSERT_TRUE(disabled.ok());
    TEST_ASSERT_FALSE(disabled.candidate.auto_update_);
    TEST_ASSERT_TRUE(has_changed(disabled, ConfigurationField::kAutoUpdate));
}

TEST_CASE("configuration submission: an invalid auto-update toggle is rejected",
          "[configuration_submission]")
{
    auto current = make_current();
    current.auto_update_ = true;
    const auto result =
        apply_submission(current, request_with({{"auto_update", "on"}}));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(SubmissionStatus::kInvalid),
                          static_cast<int>(result.status));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kAutoUpdate));
    TEST_ASSERT_TRUE(result.candidate.auto_update_);
}

TEST_CASE("configuration submission: static requires valid addresses when on",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current(), request_with({{"static_enabled", "true"},
                                      {"static_ip", "192.168.1.50"}}));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kStaticGateway));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kStaticNetmask));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kStaticDns));
    TEST_ASSERT_FALSE(has_error(result, ConfigurationField::kStaticIp));
}

TEST_CASE("configuration submission: invalid octets are rejected",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current(), request_with({{"static_enabled", "true"},
                                      {"static_ip", "192.168.01.50"},
                                      {"static_gateway", "192.168.1.1"},
                                      {"static_netmask", "255.255.255.0"},
                                      {"static_dns", "8.8.8.8"}}));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kStaticIp));
}

TEST_CASE("configuration submission: stale static values do not block DHCP",
          "[configuration_submission]")
{
    auto current = make_current();
    current.addressing_.static_ip_enabled_ = false;
    current.addressing_.dhcp_enabled_ = true;
    current.addressing_.static_ip_ = "stale";
    const auto result =
        apply_submission(current, request_with({{"sta_ssid", "HomeWiFi"}}));
    TEST_ASSERT_TRUE(result.ok());
}

TEST_CASE("configuration submission: a non-Sheets destination is rejected",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current(),
        request_with(
            {{"dest_url", "https://docs.google.com/spreadsheets/d/x/edit"}}));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(SubmissionStatus::kInvalid),
                          static_cast<int>(result.status));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kDestination));
    // The invalid value is kept in the candidate so the form re-renders it.
    TEST_ASSERT_EQUAL_STRING(
        "https://docs.google.com/spreadsheets/d/x/edit",
        result.candidate.connectivity_.destination.c_str());
}

TEST_CASE(
    "configuration submission: an oversized destination is rejected without "
    "aborting",
    "[configuration_submission]")
{
    // One past the destination capacity: the merge must report it instead of
    // assigning into the `static_string`.
    const std::string oversized(thermo::logic::kMaxDestinationLength + 1, 'd');
    const auto result = apply_submission(
        make_current(), request_with({{"dest_url", oversized.c_str()}}));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kDestination));
    TEST_ASSERT_EQUAL_STRING(
        thermo::logic::kDefaultDestination,
        result.candidate.connectivity_.destination.c_str());
}

TEST_CASE("configuration submission: changed fields are the posted fields",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current(),
        request_with({{"ap_channel", "3"}, {"sta_ssid", "HomeWiFi"}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_EQUAL_UINT(2, result.changed_fields.size());
    TEST_ASSERT_TRUE(
        has_changed(result, ConfigurationField::kAccessPointChannel));
    TEST_ASSERT_TRUE(has_changed(result, ConfigurationField::kStationSsid));
    TEST_ASSERT_FALSE(
        has_changed(result, ConfigurationField::kAccessPointSsid));
}

TEST_CASE("configuration submission: an empty request changes no fields",
          "[configuration_submission]")
{
    const auto result = apply_submission(make_current(), request_with({}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_TRUE(result.changed_fields.empty());
}

// --- Unusable values ---------------------------------------------------------

TEST_CASE("configuration submission: a non-numeric channel is rejected",
          "[configuration_submission]")
{
    const auto result =
        apply_submission(make_current(), request_with({{"ap_channel", "abc"}}));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(SubmissionStatus::kInvalid),
                          static_cast<int>(result.status));
    TEST_ASSERT_TRUE(
        has_error(result, ConfigurationField::kAccessPointChannel));
    // The field keeps its current value.
    TEST_ASSERT_EQUAL_UINT8(6, result.candidate.wifi_.access_point_.channel);
}

TEST_CASE("configuration submission: an out-of-range channel is rejected",
          "[configuration_submission]")
{
    const auto result =
        apply_submission(make_current(), request_with({{"ap_channel", "14"}}));
    TEST_ASSERT_TRUE(
        has_error(result, ConfigurationField::kAccessPointChannel));
}

TEST_CASE(
    "configuration submission: the retired client-limit field is malformed",
    "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current(), request_with({{"ap_max_connections", "2"}}));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(SubmissionStatus::kMalformed),
                          static_cast<int>(result.status));
}

TEST_CASE("configuration submission: an unknown visibility is rejected",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current(), request_with({{"ap_visibility", "sometimes"}}));
    TEST_ASSERT_TRUE(
        has_error(result, ConfigurationField::kAccessPointVisibility));
}

TEST_CASE("configuration submission: an empty AP SSID is rejected",
          "[configuration_submission]")
{
    const auto result =
        apply_submission(make_current(), request_with({{"ap_ssid", ""}}));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kAccessPointSsid));
}

TEST_CASE(
    "configuration submission: an oversized SSID is rejected without aborting",
    "[configuration_submission]")
{
    // 33 characters: one past the field's capacity, so the merge must report
    // it instead of assigning into `static_string`.
    const char* oversized = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
    const auto result = apply_submission(
        make_current(), request_with({{"ap_ssid", oversized}}));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kAccessPointSsid));
    TEST_ASSERT_EQUAL_STRING("Thermo",
                             result.candidate.wifi_.access_point_.ssid.c_str());
}

TEST_CASE("configuration submission: a 64-character password is rejected",
          "[configuration_submission]")
{
    // Fits the field's storage but exceeds the IEEE maximum of 63.
    const char* oversized =
        "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
    const auto result = apply_submission(
        make_current(), request_with({{"ap_password", oversized}}));
    TEST_ASSERT_TRUE(
        has_error(result, ConfigurationField::kAccessPointPassword));
}

TEST_CASE("configuration submission: a station needs a password",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current(),
        request_with({{"sta_ssid", "HomeWiFi"}, {"sta_password", ""}}));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kStationPassword));
}

// --- Malformed requests ------------------------------------------------------

TEST_CASE("configuration submission: an unknown field is malformed",
          "[configuration_submission]")
{
    const auto result =
        apply_submission(make_current(), request_with({{"not_a_field", "1"}}));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(SubmissionStatus::kMalformed),
                          static_cast<int>(result.status));
}

TEST_CASE("configuration submission: a duplicate field is malformed",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current(),
        request_with({{"ap_channel", "3"}, {"ap_channel", "4"}}));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(SubmissionStatus::kMalformed),
                          static_cast<int>(result.status));
}

TEST_CASE("configuration submission: a truncated request is malformed",
          "[configuration_submission]")
{
    HttpRequest request = request_with({{"ap_channel", "3"}});
    request.fields_truncated = true;
    const auto result = apply_submission(make_current(), request);
    TEST_ASSERT_EQUAL_INT(static_cast<int>(SubmissionStatus::kMalformed),
                          static_cast<int>(result.status));
}

// --- Sensor names
// -------------------------------------------------------------

namespace {

using thermo::espidfcpp::OnewireDeviceId;
using thermo::logic::kSensorNameMaxLength;
using thermo::logic::parse_device_id;
using thermo::logic::SensorNameMapping;

constexpr char kFirstId[] = "28FF64A1B21603C4";
constexpr char kSecondId[] = "2811223344556677";

constexpr char kFirstField[] = "sensor_name_28FF64A1B21603C4";
constexpr char kSecondField[] = "sensor_name_2811223344556677";

OnewireDeviceId device_id_from(std::string_view text)
{
    const auto parsed = parse_device_id(text);
    TEST_ASSERT_TRUE(parsed.has_value());
    return *parsed;
}

ConfigurationData make_current_with_sensors()
{
    ConfigurationData data = make_current();
    data.sensor_name_mappings_.push_back(
        SensorNameMapping{device_id_from(kFirstId), "Garage"});
    data.sensor_name_mappings_.push_back(
        SensorNameMapping{device_id_from(kSecondId), "Kitchen"});
    return data;
}

char const* sensor_name_of(ConfigurationData const& data, std::string_view id)
{
    const auto device_id = parse_device_id(id);
    TEST_ASSERT_TRUE(device_id.has_value());
    for (const auto& mapping : data.sensor_name_mappings_) {
        if (mapping.device_id_ == *device_id) {
            return mapping.sensor_name_.c_str();
        }
    }
    TEST_FAIL_MESSAGE("mapping not found");
    return "";
}

}  // namespace

TEST_CASE("configuration submission: a sensor name row updates its mapping",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current_with_sensors(), request_with({{kFirstField, "Patio"}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_TRUE(has_changed(result, ConfigurationField::kSensorNames));
    TEST_ASSERT_EQUAL_UINT(1, result.changed_fields.size());
    TEST_ASSERT_EQUAL_STRING("Patio",
                             sensor_name_of(result.candidate, kFirstId));
    // The other mapping is untouched.
    TEST_ASSERT_EQUAL_STRING("Kitchen",
                             sensor_name_of(result.candidate, kSecondId));
}

TEST_CASE("configuration submission: an empty sensor name means the ROM ID",
          "[configuration_submission]")
{
    const auto result = apply_submission(make_current_with_sensors(),
                                         request_with({{kFirstField, ""}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_EQUAL_STRING(kFirstId,
                             sensor_name_of(result.candidate, kFirstId));
}

TEST_CASE("configuration submission: a sensor name is trimmed",
          "[configuration_submission]")
{
    const auto result =
        apply_submission(make_current_with_sensors(),
                         request_with({{kFirstField, "  Patio  "}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_EQUAL_STRING("Patio",
                             sensor_name_of(result.candidate, kFirstId));
}

TEST_CASE("configuration submission: several sensor rows mark the field once",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current_with_sensors(),
        request_with({{kFirstField, "Patio"}, {kSecondField, "Porch"}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_EQUAL_UINT(1, result.changed_fields.size());
    TEST_ASSERT_TRUE(has_changed(result, ConfigurationField::kSensorNames));
    TEST_ASSERT_EQUAL_STRING("Patio",
                             sensor_name_of(result.candidate, kFirstId));
    TEST_ASSERT_EQUAL_STRING("Porch",
                             sensor_name_of(result.candidate, kSecondId));
}

TEST_CASE("configuration submission: a lower-case ROM ID suffix is accepted",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current_with_sensors(),
        request_with({{"sensor_name_28ff64a1b21603c4", "Patio"}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_EQUAL_STRING("Patio",
                             sensor_name_of(result.candidate, kFirstId));
}

TEST_CASE("configuration submission: a 32-character sensor name is accepted",
          "[configuration_submission]")
{
    const std::string name(kSensorNameMaxLength, 'a');
    const auto result =
        apply_submission(make_current_with_sensors(),
                         request_with({{kFirstField, name.c_str()}}));
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_EQUAL_STRING(name.c_str(),
                             sensor_name_of(result.candidate, kFirstId));
}

TEST_CASE("configuration submission: an oversized sensor name is rejected",
          "[configuration_submission]")
{
    // One past the capacity: the merge must report it instead of asserting.
    const std::string oversized(kSensorNameMaxLength + 1, 'a');
    const auto result =
        apply_submission(make_current_with_sensors(),
                         request_with({{kFirstField, oversized.c_str()}}));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(SubmissionStatus::kInvalid),
                          static_cast<int>(result.status));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kSensorNames));
    // The old name is kept.
    TEST_ASSERT_EQUAL_STRING("Garage",
                             sensor_name_of(result.candidate, kFirstId));
}

TEST_CASE("configuration submission: an unknown ROM ID is malformed",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current_with_sensors(),
        request_with({{"sensor_name_28AAAAAAAAAAAAAAAA", "Patio"}}));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(SubmissionStatus::kMalformed),
                          static_cast<int>(result.status));
    TEST_ASSERT_EQUAL_STRING("Garage",
                             sensor_name_of(result.candidate, kFirstId));
}

TEST_CASE("configuration submission: a duplicate sensor row is malformed",
          "[configuration_submission]")
{
    // The same ROM ID twice, once in lower case: still the same sensor.
    const auto result = apply_submission(
        make_current_with_sensors(),
        request_with({{kFirstField, "Patio"},
                      {"sensor_name_28ff64a1b21603c4", "Porch"}}));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(SubmissionStatus::kMalformed),
                          static_cast<int>(result.status));
}

TEST_CASE("configuration submission: the sensor name marker is malformed",
          "[configuration_submission]")
{
    // `sensor_names` names the pseudo-field; only `sensor_name_<ROMID>` rows
    // may post it.
    const auto result = apply_submission(
        make_current_with_sensors(), request_with({{"sensor_names", "Patio"}}));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(SubmissionStatus::kMalformed),
                          static_cast<int>(result.status));
}

TEST_CASE("configuration submission: a non-printable sensor name is rejected",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current_with_sensors(), request_with({{kFirstField, "Gar\tage"}}));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(SubmissionStatus::kInvalid),
                          static_cast<int>(result.status));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kSensorNames));
}

TEST_CASE("configuration submission: duplicate sensor names are rejected",
          "[configuration_submission]")
{
    const auto result = apply_submission(
        make_current_with_sensors(),
        request_with({{kFirstField, "Patio"}, {kSecondField, "patio"}}));
    TEST_ASSERT_EQUAL_INT(static_cast<int>(SubmissionStatus::kInvalid),
                          static_cast<int>(result.status));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kSensorNames));
}
