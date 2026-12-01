// Tests for the configuration validation rules (§5.1.1).
//
// The rules are pure, so every boundary is exercised directly: the length
// limits that a `static_string` can represent (longer values cannot even be
// assigned), the numeric ranges, the visibility enum, and the station's
// "empty SSID means no station" rule.
#include "logic/configuration_validation.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>
#include <cstdint>

#include "espidfcpp/wifi_types.hpp"
#include "logic/configuration_data.hpp"
#include "unity.h"
#include "utility/static_string.hpp"

namespace {

using thermo::espidfcpp::SsidVisibility;
using thermo::logic::ConfigurationData;
using thermo::logic::ConfigurationField;
using thermo::logic::ConfigurationValidationResult;
using thermo::logic::validate_configuration;

ConfigurationData make_valid()
{
    ConfigurationData data;
    data.wifi_.access_point_.ssid = "Thermo";
    data.wifi_.access_point_.password = "thermo12";
    data.wifi_.access_point_.channel = 6;
    data.wifi_.access_point_.max_connections = 4;
    data.wifi_.access_point_.visibility = SsidVisibility::visible;
    data.wifi_.station_.ssid = "";
    data.wifi_.station_.password = "";
    return data;
}

bool has_error(ConfigurationValidationResult const& result,
               ConfigurationField field)
{
    for (const auto& error : result.errors) {
        if (error.field == field) {
            return true;
        }
    }
    return false;
}

// A string of exactly `n` printable characters, for capacity boundaries.
template<std::size_t N>
constexpr thermo::utility::static_string<N> repeated(char c)
{
    thermo::utility::static_string<N> out;
    for (std::size_t i = 0; i < N; ++i) {
        out.push_back(c);
    }
    return out;
}

}  // namespace

// --- Valid configuration -----------------------------------------------------

TEST_CASE("configuration validation: a valid configuration passes",
          "[configuration_validation]")
{
    const auto result = validate_configuration(make_valid());
    TEST_ASSERT_TRUE(result.ok());
    TEST_ASSERT_EQUAL_UINT(0, result.errors.size());
}

// --- Access point SSID -------------------------------------------------------

TEST_CASE("configuration validation: an empty AP SSID is rejected",
          "[configuration_validation]")
{
    auto data = make_valid();
    data.wifi_.access_point_.ssid = "";
    const auto result = validate_configuration(data);
    TEST_ASSERT_FALSE(result.ok());
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kAccessPointSsid));
}

TEST_CASE("configuration validation: a full-length AP SSID is accepted",
          "[configuration_validation]")
{
    auto data = make_valid();
    data.wifi_.access_point_.ssid =
        repeated<thermo::espidfcpp::kMaxSsidLength>('A');
    TEST_ASSERT_TRUE(validate_configuration(data).ok());
}

// --- Access point password ---------------------------------------------------

TEST_CASE("configuration validation: an empty AP password is rejected",
          "[configuration_validation]")
{
    auto data = make_valid();
    data.wifi_.access_point_.password = "";
    const auto result = validate_configuration(data);
    TEST_ASSERT_FALSE(result.ok());
    TEST_ASSERT_TRUE(
        has_error(result, ConfigurationField::kAccessPointPassword));
}

TEST_CASE("configuration validation: AP password length boundaries",
          "[configuration_validation]")
{
    auto data = make_valid();
    data.wifi_.access_point_.password =
        repeated<thermo::espidfcpp::kMinPasswordLength - 1>('a');
    TEST_ASSERT_FALSE(validate_configuration(data).ok());

    data.wifi_.access_point_.password =
        repeated<thermo::espidfcpp::kMinPasswordLength>('a');
    TEST_ASSERT_TRUE(validate_configuration(data).ok());

    data.wifi_.access_point_.password =
        repeated<thermo::espidfcpp::kMaxPasswordLength>('a');
    TEST_ASSERT_TRUE(validate_configuration(data).ok());

    data.wifi_.access_point_.password =
        repeated<thermo::espidfcpp::kMaxPasswordLength + 1>('a');
    TEST_ASSERT_FALSE(validate_configuration(data).ok());
}

// --- Access point channel ----------------------------------------------------

TEST_CASE("configuration validation: channel boundaries",
          "[configuration_validation]")
{
    auto data = make_valid();
    data.wifi_.access_point_.channel =
        static_cast<std::uint8_t>(thermo::logic::kMinWifiChannel - 1);
    TEST_ASSERT_FALSE(validate_configuration(data).ok());

    data.wifi_.access_point_.channel = thermo::logic::kMinWifiChannel;
    TEST_ASSERT_TRUE(validate_configuration(data).ok());

    data.wifi_.access_point_.channel = thermo::logic::kMaxWifiChannel;
    TEST_ASSERT_TRUE(validate_configuration(data).ok());

    data.wifi_.access_point_.channel =
        static_cast<std::uint8_t>(thermo::logic::kMaxWifiChannel + 1);
    TEST_ASSERT_FALSE(validate_configuration(data).ok());
}

// --- Access point client limit ----------------------------------------------

TEST_CASE("configuration validation: max connections boundaries",
          "[configuration_validation]")
{
    auto data = make_valid();
    data.wifi_.access_point_.max_connections = static_cast<std::uint8_t>(
        thermo::logic::kMinAccessPointConnections - 1);
    TEST_ASSERT_FALSE(validate_configuration(data).ok());

    data.wifi_.access_point_.max_connections =
        thermo::logic::kMinAccessPointConnections;
    TEST_ASSERT_TRUE(validate_configuration(data).ok());

    data.wifi_.access_point_.max_connections =
        thermo::logic::kMaxAccessPointConnections;
    TEST_ASSERT_TRUE(validate_configuration(data).ok());

    data.wifi_.access_point_.max_connections = static_cast<std::uint8_t>(
        thermo::logic::kMaxAccessPointConnections + 1);
    TEST_ASSERT_FALSE(validate_configuration(data).ok());
}

// --- Access point visibility -------------------------------------------------

TEST_CASE("configuration validation: both visibility values are accepted",
          "[configuration_validation]")
{
    auto data = make_valid();
    data.wifi_.access_point_.visibility = SsidVisibility::hidden;
    TEST_ASSERT_TRUE(validate_configuration(data).ok());

    data.wifi_.access_point_.visibility = SsidVisibility::visible;
    TEST_ASSERT_TRUE(validate_configuration(data).ok());
}

TEST_CASE("configuration validation: an out-of-range visibility is rejected",
          "[configuration_validation]")
{
    auto data = make_valid();
    data.wifi_.access_point_.visibility = static_cast<SsidVisibility>(2);
    const auto result = validate_configuration(data);
    TEST_ASSERT_FALSE(result.ok());
    TEST_ASSERT_TRUE(
        has_error(result, ConfigurationField::kAccessPointVisibility));
}

// --- Station -----------------------------------------------------------------

TEST_CASE("configuration validation: an empty station is allowed",
          "[configuration_validation]")
{
    auto data = make_valid();
    data.wifi_.station_.ssid = "";
    data.wifi_.station_.password = "";
    TEST_ASSERT_TRUE(validate_configuration(data).ok());
}

TEST_CASE("configuration validation: an empty station may keep a password",
          "[configuration_validation]")
{
    auto data = make_valid();
    data.wifi_.station_.ssid = "";
    data.wifi_.station_.password = "station12";
    TEST_ASSERT_TRUE(validate_configuration(data).ok());
}

TEST_CASE("configuration validation: a configured station requires a password",
          "[configuration_validation]")
{
    auto data = make_valid();
    data.wifi_.station_.ssid = "OfficeWiFi";
    data.wifi_.station_.password = "";
    const auto result = validate_configuration(data);
    TEST_ASSERT_FALSE(result.ok());
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kStationPassword));
}

TEST_CASE("configuration validation: station password length boundaries",
          "[configuration_validation]")
{
    auto data = make_valid();
    data.wifi_.station_.ssid = "OfficeWiFi";

    data.wifi_.station_.password =
        repeated<thermo::espidfcpp::kMinPasswordLength - 1>('a');
    TEST_ASSERT_FALSE(validate_configuration(data).ok());

    data.wifi_.station_.password =
        repeated<thermo::espidfcpp::kMinPasswordLength>('a');
    TEST_ASSERT_TRUE(validate_configuration(data).ok());

    data.wifi_.station_.password =
        repeated<thermo::espidfcpp::kMaxPasswordLength>('a');
    TEST_ASSERT_TRUE(validate_configuration(data).ok());

    data.wifi_.station_.password =
        repeated<thermo::espidfcpp::kMaxPasswordLength + 1>('a');
    TEST_ASSERT_FALSE(validate_configuration(data).ok());
}

TEST_CASE("configuration validation: a full-length station SSID is accepted",
          "[configuration_validation]")
{
    auto data = make_valid();
    data.wifi_.station_.ssid = repeated<thermo::espidfcpp::kMaxSsidLength>('A');
    data.wifi_.station_.password = "station12";
    TEST_ASSERT_TRUE(validate_configuration(data).ok());
}

// --- Multiple failures -------------------------------------------------------

TEST_CASE("configuration validation: every bad field is reported",
          "[configuration_validation]")
{
    auto data = make_valid();
    data.wifi_.access_point_.ssid = "";
    data.wifi_.access_point_.password = "";
    data.wifi_.access_point_.channel = 0;
    data.wifi_.access_point_.max_connections = 0;
    data.wifi_.access_point_.visibility = static_cast<SsidVisibility>(7);
    data.wifi_.station_.ssid = "OfficeWiFi";
    data.wifi_.station_.password = "";

    const auto result = validate_configuration(data);
    TEST_ASSERT_FALSE(result.ok());
    // Every invalid field is reported: AP SSID, AP password, channel, client
    // limit, visibility, and the station password (the station SSID is set but
    // its password is empty).
    TEST_ASSERT_EQUAL_UINT(6, result.errors.size());
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kAccessPointSsid));
    TEST_ASSERT_TRUE(
        has_error(result, ConfigurationField::kAccessPointPassword));
    TEST_ASSERT_TRUE(
        has_error(result, ConfigurationField::kAccessPointChannel));
    TEST_ASSERT_TRUE(
        has_error(result, ConfigurationField::kAccessPointMaxConnections));
    TEST_ASSERT_TRUE(
        has_error(result, ConfigurationField::kAccessPointVisibility));
    TEST_ASSERT_TRUE(has_error(result, ConfigurationField::kStationPassword));
}
