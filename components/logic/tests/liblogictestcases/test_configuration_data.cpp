// Tests for configuration persistence (§5.2).
//
// The namespace's keys are erased before every case so the cases neither depend
// on each other nor on data left by an earlier run. `read_configuration_data()`
// creates the namespace itself, so cases do not need to pre-create it. The
// cases run on both the host (`linux`) and the ESP32-S3 executor.
//
// Coverage:
//
//   * an empty namespace returning the factory AP defaults and remaining
//     openable in read mode;
//   * write/read round trips and replacement of stored values for both the
//     access point and the station;
//   * empty strings and strings at each field's maximum capacity;
//   * the station and AP-setting NVS keys in both read and write directions;
//   * ROM ID formatting/parsing and sensor-name trimming/normalization.

#include "logic/configuration_data.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "nvs.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string_view>

#include "espidfcpp/nvs.hpp"
#include "espidfcpp/wifi_types.hpp"
#include "unity.h"
#include "utility/static_string.hpp"

namespace {

using thermo::espidfcpp::Nvs;
using thermo::espidfcpp::NvsMode;
using thermo::espidfcpp::SsidPresence;
using thermo::espidfcpp::SsidVisibility;
using thermo::logic::ConfigurationData;
using thermo::logic::ConfigurationField;
using thermo::logic::ConfigurationFields;
using thermo::logic::read_configuration_data;
using thermo::logic::write_configuration_data;
using thermo::logic::write_configuration_fields;
using thermo::utility::static_string;

constexpr char kNamespace[] = "thermo_cfg";
constexpr char kApSsid[] = "ap_ssid";
constexpr char kApChannel[] = "ap_channel";
constexpr char kApMaxConnections[] = "ap_max_clients";
constexpr char kApVisibility[] = "ap_visibility";
constexpr char kStaSsid[] = "sta_ssid";
constexpr char kStaPass[] = "sta_pass";
constexpr char kStaticIpEnabledKey[] = "static_en";
constexpr char kDhcpEnabledKey[] = "dhcp_en";
constexpr char kStaticIpKey[] = "static_ip";
constexpr char kStaticGatewayKey[] = "static_gw";
constexpr char kStaticNetmaskKey[] = "static_mask";
constexpr char kStaticDnsKey[] = "static_dns";
constexpr char kNtpHostKey[] = "ntp_host";
constexpr char kDestinationKey[] = "dest_url";
constexpr char kPollIntervalKey[] = "interval_s";
constexpr char kAutoUpdateKey[] = "auto_update";
constexpr char kDefaultApSsid[] = "thermo";
constexpr char kDefaultApPassword[] = "thermo12";

void erase_configuration_keys()
{
    // Flash must be initialized before opening a namespace handle.
    Nvs<NvsMode::ReadWrite>::init_nvs_flash();

    nvs_handle_t handle = 0;
    ESP_ERROR_CHECK(nvs_open(kNamespace, NVS_READWRITE, &handle));
    ESP_ERROR_CHECK(nvs_erase_all(handle));
    ESP_ERROR_CHECK(nvs_commit(handle));
    nvs_close(handle);
}

void set_station_credentials(ConfigurationData& data, char const* ssid,
                             char const* password)
{
    data.wifi_.station_.ssid = ssid;
    data.wifi_.station_.password = password;
}

}  // namespace

// --- Reading ----------------------------------------------------------------

TEST_CASE("configuration data: an empty namespace reads the factory defaults",
          "[configuration]")
{
    erase_configuration_keys();

    const auto data = read_configuration_data();
    TEST_ASSERT_EQUAL_STRING(kDefaultApSsid,
                             data.wifi_.access_point_.ssid.c_str());
    TEST_ASSERT_EQUAL_STRING(kDefaultApPassword,
                             data.wifi_.access_point_.password.c_str());
    TEST_ASSERT_EQUAL_UINT8(1, data.wifi_.access_point_.channel);
    TEST_ASSERT_EQUAL_UINT8(1, data.wifi_.access_point_.max_connections);
    TEST_ASSERT_TRUE(data.wifi_.access_point_.visibility ==
                     SsidVisibility::visible);
    TEST_ASSERT_TRUE(data.wifi_.station_.ssid_presence() ==
                     SsidPresence::absent);
    TEST_ASSERT_EQUAL_STRING("", data.wifi_.station_.password.data());
    TEST_ASSERT_FALSE(data.addressing_.static_ip_enabled_);
    TEST_ASSERT_TRUE(data.addressing_.dhcp_enabled_);
    TEST_ASSERT_TRUE(data.addressing_.static_ip_.empty());
    TEST_ASSERT_TRUE(data.addressing_.static_gateway_.empty());
    TEST_ASSERT_TRUE(data.addressing_.static_netmask_.empty());
    TEST_ASSERT_TRUE(data.addressing_.static_dns_.empty());
    TEST_ASSERT_EQUAL_STRING("time.nrc.ca",
                             data.connectivity_.ntp_host.c_str());
    TEST_ASSERT_EQUAL_STRING(thermo::logic::kDefaultDestination,
                             data.connectivity_.destination.c_str());
    TEST_ASSERT_EQUAL_UINT32(thermo::logic::kDefaultPollIntervalSeconds,
                             data.connectivity_.poll_interval_seconds);
    TEST_ASSERT_FALSE(data.auto_update_);

    // The read must leave the namespace present and openable in Read mode.
    Nvs<NvsMode::Read> verify{kNamespace};
    TEST_ASSERT_EQUAL_STRING("fallback",
                             verify.read<32>(kApSsid, "fallback").c_str());
    TEST_ASSERT_EQUAL_UINT8(
        99, verify.read<std::uint8_t>(kApChannel, std::uint8_t{99}));
    TEST_ASSERT_EQUAL_UINT8(
        99, verify.read<std::uint8_t>(kApMaxConnections, std::uint8_t{99}));
    TEST_ASSERT_EQUAL_UINT8(
        99, verify.read<std::uint8_t>(kApVisibility, std::uint8_t{99}));
    TEST_ASSERT_EQUAL_STRING("fallback",
                             verify.read<32>(kStaSsid, "fallback").c_str());
    TEST_ASSERT_EQUAL_STRING("fallback",
                             verify.read<64>(kStaPass, "fallback").c_str());
    TEST_ASSERT_EQUAL_UINT8(
        2, verify.read<std::uint8_t>(kStaticIpEnabledKey, std::uint8_t{2}));
    TEST_ASSERT_EQUAL_UINT8(
        2, verify.read<std::uint8_t>(kDhcpEnabledKey, std::uint8_t{2}));
    TEST_ASSERT_EQUAL_STRING("fallback",
                             verify.read<15>(kStaticIpKey, "fallback").c_str());
    TEST_ASSERT_EQUAL_STRING(
        "fallback", verify.read<15>(kStaticGatewayKey, "fallback").c_str());
    TEST_ASSERT_EQUAL_STRING(
        "fallback", verify.read<15>(kStaticNetmaskKey, "fallback").c_str());
    TEST_ASSERT_EQUAL_STRING(
        "fallback", verify.read<15>(kStaticDnsKey, "fallback").c_str());
    TEST_ASSERT_EQUAL_STRING("fallback",
                             verify.read<64>(kNtpHostKey, "fallback").c_str());
    TEST_ASSERT_EQUAL_STRING(
        "fallback", verify.read<1024>(kDestinationKey, "fallback").c_str());
    TEST_ASSERT_EQUAL_UINT32(
        99, verify.read<std::uint32_t>(kPollIntervalKey, std::uint32_t{99}));
    TEST_ASSERT_EQUAL_UINT8(
        2, verify.read<std::uint8_t>(kAutoUpdateKey, std::uint8_t{2}));
}

// --- Writing ----------------------------------------------------------------

TEST_CASE("configuration data: write and read round trip", "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    written.wifi_.access_point_.ssid = "ThermoSetup";
    written.wifi_.access_point_.password = "setup1234";
    written.wifi_.access_point_.channel = 6;
    written.wifi_.access_point_.visibility = SsidVisibility::hidden;
    set_station_credentials(written, "HomeNetwork", "station1234");
    written.addressing_.static_ip_enabled_ = true;
    written.addressing_.dhcp_enabled_ = false;
    written.addressing_.static_ip_ = "192.168.1.50";
    written.addressing_.static_gateway_ = "192.168.1.1";
    written.addressing_.static_netmask_ = "255.255.255.0";
    written.addressing_.static_dns_ = "8.8.8.8";
    written.connectivity_.ntp_host = "pool.example.org";
    written.connectivity_.destination =
        "https://script.google.com/macros/s/ROUNDTRIP/exec";
    write_configuration_data(written);

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_STRING("ThermoSetup",
                             read_back.wifi_.access_point_.ssid.c_str());
    TEST_ASSERT_EQUAL_STRING("setup1234",
                             read_back.wifi_.access_point_.password.c_str());
    TEST_ASSERT_EQUAL_UINT8(6, read_back.wifi_.access_point_.channel);
    TEST_ASSERT_EQUAL_UINT8(1, read_back.wifi_.access_point_.max_connections);
    TEST_ASSERT_TRUE(read_back.wifi_.access_point_.visibility ==
                     SsidVisibility::hidden);
    TEST_ASSERT_EQUAL_STRING("HomeNetwork",
                             read_back.wifi_.station_.ssid.data());
    TEST_ASSERT_EQUAL_STRING("station1234",
                             read_back.wifi_.station_.password.data());
    TEST_ASSERT_TRUE(read_back.addressing_.static_ip_enabled_);
    TEST_ASSERT_FALSE(read_back.addressing_.dhcp_enabled_);
    TEST_ASSERT_EQUAL_STRING("192.168.1.50",
                             read_back.addressing_.static_ip_.c_str());
    TEST_ASSERT_EQUAL_STRING("192.168.1.1",
                             read_back.addressing_.static_gateway_.c_str());
    TEST_ASSERT_EQUAL_STRING("255.255.255.0",
                             read_back.addressing_.static_netmask_.c_str());
    TEST_ASSERT_EQUAL_STRING("8.8.8.8",
                             read_back.addressing_.static_dns_.c_str());
    TEST_ASSERT_EQUAL_STRING("pool.example.org",
                             read_back.connectivity_.ntp_host.c_str());
    TEST_ASSERT_EQUAL_STRING(
        "https://script.google.com/macros/s/ROUNDTRIP/exec",
        read_back.connectivity_.destination.c_str());
}

TEST_CASE("configuration data: a second write replaces stored values",
          "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    written.wifi_.access_point_.ssid = "first-ssid";
    written.wifi_.access_point_.password = "first-password";
    written.wifi_.access_point_.channel = 1;
    written.wifi_.access_point_.visibility = SsidVisibility::visible;
    set_station_credentials(written, "first-station", "first-station-password");
    write_configuration_data(written);

    written.wifi_.access_point_.ssid = "second-ssid";
    written.wifi_.access_point_.password = "second-password";
    written.wifi_.access_point_.channel = 11;
    written.wifi_.access_point_.visibility = SsidVisibility::hidden;
    set_station_credentials(written, "second-station",
                            "second-station-password");
    write_configuration_data(written);

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_STRING("second-ssid",
                             read_back.wifi_.access_point_.ssid.c_str());
    TEST_ASSERT_EQUAL_STRING("second-password",
                             read_back.wifi_.access_point_.password.c_str());
    TEST_ASSERT_EQUAL_UINT8(11, read_back.wifi_.access_point_.channel);
    TEST_ASSERT_EQUAL_UINT8(1, read_back.wifi_.access_point_.max_connections);
    TEST_ASSERT_TRUE(read_back.wifi_.access_point_.visibility ==
                     SsidVisibility::hidden);
    TEST_ASSERT_EQUAL_STRING("second-station",
                             read_back.wifi_.station_.ssid.data());
    TEST_ASSERT_EQUAL_STRING("second-station-password",
                             read_back.wifi_.station_.password.data());
}

TEST_CASE("configuration data: a partial write leaves other keys untouched",
          "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData first;
    first.wifi_.access_point_.ssid = "first-ssid";
    first.wifi_.access_point_.password = "first-password";
    first.wifi_.access_point_.channel = 1;
    first.wifi_.access_point_.visibility = SsidVisibility::visible;
    set_station_credentials(first, "first-station", "first-station-password");
    write_configuration_data(first);

    // Only the channel is selected, so the other changed values in `second`
    // must not reach NVS.
    ConfigurationData second = first;
    second.wifi_.access_point_.ssid = "second-ssid";
    second.wifi_.access_point_.channel = 11;
    second.wifi_.station_.ssid = "second-station";

    ConfigurationFields fields;
    fields.push_back(ConfigurationField::kAccessPointChannel);
    write_configuration_fields(second, fields);

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_STRING("first-ssid",
                             read_back.wifi_.access_point_.ssid.c_str());
    TEST_ASSERT_EQUAL_UINT8(11, read_back.wifi_.access_point_.channel);
    TEST_ASSERT_EQUAL_STRING("first-station",
                             read_back.wifi_.station_.ssid.c_str());
    TEST_ASSERT_EQUAL_STRING("first-station-password",
                             read_back.wifi_.station_.password.c_str());
}

TEST_CASE("configuration data: empty strings round trip", "[configuration]")
{
    erase_configuration_keys();

    const ConfigurationData written;
    write_configuration_data(written);

    const auto read_back = read_configuration_data();
    TEST_ASSERT_TRUE(read_back.wifi_.access_point_.ssid.empty());
    TEST_ASSERT_TRUE(read_back.wifi_.access_point_.password.empty());
    TEST_ASSERT_EQUAL_UINT8(1, read_back.wifi_.access_point_.channel);
    TEST_ASSERT_EQUAL_UINT8(1, read_back.wifi_.access_point_.max_connections);
    TEST_ASSERT_TRUE(read_back.wifi_.access_point_.visibility ==
                     SsidVisibility::visible);
    TEST_ASSERT_TRUE(read_back.wifi_.station_.ssid_presence() ==
                     SsidPresence::absent);
    TEST_ASSERT_EQUAL_STRING("", read_back.wifi_.station_.password.data());
}

TEST_CASE("configuration data: maximum-capacity strings round trip",
          "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    for (std::size_t i = 0; i < written.wifi_.access_point_.ssid.capacity();
         ++i) {
        written.wifi_.access_point_.ssid.push_back('a');
    }
    for (std::size_t i = 0; i < written.wifi_.access_point_.password.capacity();
         ++i) {
        written.wifi_.access_point_.password.push_back('p');
    }
    for (std::size_t i = 0; i < thermo::espidfcpp::kMaxSsidLength; ++i) {
        written.wifi_.station_.ssid[i] = 's';
    }
    written.wifi_.station_.ssid[thermo::espidfcpp::kMaxSsidLength] = '\0';
    for (std::size_t i = 0; i < thermo::espidfcpp::kMaxPasswordLength; ++i) {
        written.wifi_.station_.password[i] = 't';
    }
    written.wifi_.station_.password[thermo::espidfcpp::kMaxPasswordLength] =
        '\0';
    written.connectivity_.ntp_host.clear();
    written.connectivity_.destination.clear();
    for (std::size_t i = 0; i < written.connectivity_.ntp_host.capacity();
         ++i) {
        written.connectivity_.ntp_host.push_back('n');
    }
    for (std::size_t i = 0; i < written.connectivity_.destination.capacity();
         ++i) {
        written.connectivity_.destination.push_back(i == 0 ? 'h' : 'd');
    }
    write_configuration_data(written);

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_UINT(written.wifi_.access_point_.ssid.size(),
                           read_back.wifi_.access_point_.ssid.size());
    TEST_ASSERT_EQUAL_UINT(written.wifi_.access_point_.password.size(),
                           read_back.wifi_.access_point_.password.size());
    TEST_ASSERT_EQUAL_UINT(std::strlen(written.wifi_.station_.ssid.data()),
                           std::strlen(read_back.wifi_.station_.ssid.data()));
    TEST_ASSERT_EQUAL_UINT(
        std::strlen(written.wifi_.station_.password.data()),
        std::strlen(read_back.wifi_.station_.password.data()));
    TEST_ASSERT_EQUAL_STRING(written.wifi_.access_point_.ssid.c_str(),
                             read_back.wifi_.access_point_.ssid.c_str());
    TEST_ASSERT_EQUAL_STRING(written.wifi_.access_point_.password.c_str(),
                             read_back.wifi_.access_point_.password.c_str());
    TEST_ASSERT_EQUAL_STRING(written.wifi_.station_.ssid.data(),
                             read_back.wifi_.station_.ssid.data());
    TEST_ASSERT_EQUAL_STRING(written.wifi_.station_.password.data(),
                             read_back.wifi_.station_.password.data());
    TEST_ASSERT_EQUAL_UINT(written.connectivity_.ntp_host.size(),
                           read_back.connectivity_.ntp_host.size());
    TEST_ASSERT_EQUAL_UINT(written.connectivity_.destination.size(),
                           read_back.connectivity_.destination.size());
    TEST_ASSERT_EQUAL_STRING(written.connectivity_.ntp_host.c_str(),
                             read_back.connectivity_.ntp_host.c_str());
    TEST_ASSERT_EQUAL_STRING(written.connectivity_.destination.c_str(),
                             read_back.connectivity_.destination.c_str());
}

TEST_CASE("configuration data: connectivity targets use their NVS keys",
          "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    written.connectivity_.ntp_host = "ntp.example.org";
    written.connectivity_.destination = "https://example.org/dest";
    write_configuration_data(written);

    {
        Nvs<NvsMode::Read> verify{kNamespace};
        TEST_ASSERT_EQUAL_STRING(
            "ntp.example.org", verify.read<64>(kNtpHostKey, "missing").c_str());
        TEST_ASSERT_EQUAL_STRING(
            "https://example.org/dest",
            verify.read<1024>(kDestinationKey, "missing").c_str());
    }

    // Seed the keys through NVS directly: the reader must find them without
    // going through write_configuration_data().
    {
        Nvs<NvsMode::ReadWrite> seed{kNamespace};
        seed.write(kNtpHostKey, static_string<64>{"seed-ntp.example"});
        seed.write(kDestinationKey,
                   static_string<1024>{"https://seed.example/upload"});
    }

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_STRING("seed-ntp.example",
                             read_back.connectivity_.ntp_host.c_str());
    TEST_ASSERT_EQUAL_STRING("https://seed.example/upload",
                             read_back.connectivity_.destination.c_str());
}

TEST_CASE("configuration data: polling interval uses its NVS key",
          "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    written.connectivity_.poll_interval_seconds = 14400;
    write_configuration_data(written);

    {
        Nvs<NvsMode::Read> verify{kNamespace};
        TEST_ASSERT_EQUAL_UINT32(
            14400,
            verify.read<std::uint32_t>(kPollIntervalKey, std::uint32_t{99}));
    }

    // Seed an invalid value directly: the reader must fall back to the
    // default instead of surfacing a configuration the server would reject.
    {
        Nvs<NvsMode::ReadWrite> seed{kNamespace};
        seed.write(kPollIntervalKey, std::uint32_t{123});
    }
    const auto invalid = read_configuration_data();
    TEST_ASSERT_EQUAL_UINT32(thermo::logic::kDefaultPollIntervalSeconds,
                             invalid.connectivity_.poll_interval_seconds);

    {
        Nvs<NvsMode::ReadWrite> seed{kNamespace};
        seed.write(kPollIntervalKey, std::uint32_t{21600});
    }
    const auto valid = read_configuration_data();
    TEST_ASSERT_EQUAL_UINT32(21600, valid.connectivity_.poll_interval_seconds);
}

TEST_CASE(
    "configuration data: a partial polling interval write changes only "
    "interval_s",
    "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData first;
    write_configuration_data(first);

    ConfigurationData second = first;
    second.connectivity_.poll_interval_seconds = 7200;
    second.connectivity_.ntp_host = "other.example";

    ConfigurationFields fields;
    fields.push_back(ConfigurationField::kPollInterval);
    write_configuration_fields(second, fields);

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_UINT32(7200,
                             read_back.connectivity_.poll_interval_seconds);
    TEST_ASSERT_EQUAL_STRING(thermo::logic::kDefaultNtpHost,
                             read_back.connectivity_.ntp_host.c_str());
}

TEST_CASE("configuration data: automatic updates use their NVS key",
          "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    written.auto_update_ = true;
    write_configuration_data(written);

    {
        Nvs<NvsMode::Read> verify{kNamespace};
        TEST_ASSERT_EQUAL_UINT8(
            1, verify.read<std::uint8_t>(kAutoUpdateKey, std::uint8_t{9}));
    }
    TEST_ASSERT_TRUE(read_configuration_data().auto_update_);

    // Seed each value directly: the reader must expose the stored state.
    {
        Nvs<NvsMode::ReadWrite> seed{kNamespace};
        seed.write(kAutoUpdateKey, false);
    }
    TEST_ASSERT_FALSE(read_configuration_data().auto_update_);

    {
        Nvs<NvsMode::ReadWrite> seed{kNamespace};
        seed.write(kAutoUpdateKey, true);
    }
    TEST_ASSERT_TRUE(read_configuration_data().auto_update_);
}

TEST_CASE("configuration data: addressing settings use their NVS keys",
          "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    written.addressing_.static_ip_enabled_ = true;
    written.addressing_.dhcp_enabled_ = false;
    written.addressing_.static_ip_ = "10.0.0.20";
    written.addressing_.static_gateway_ = "10.0.0.1";
    written.addressing_.static_netmask_ = "255.255.255.0";
    written.addressing_.static_dns_ = "10.0.0.2";
    write_configuration_data(written);

    {
        Nvs<NvsMode::Read> verify{kNamespace};
        TEST_ASSERT_EQUAL_UINT8(
            1, verify.read<std::uint8_t>(kStaticIpEnabledKey, std::uint8_t{9}));
        TEST_ASSERT_EQUAL_UINT8(
            0, verify.read<std::uint8_t>(kDhcpEnabledKey, std::uint8_t{9}));
        TEST_ASSERT_EQUAL_STRING(
            "10.0.0.20", verify.read<15>(kStaticIpKey, "missing").c_str());
        TEST_ASSERT_EQUAL_STRING(
            "10.0.0.1", verify.read<15>(kStaticGatewayKey, "missing").c_str());
        TEST_ASSERT_EQUAL_STRING(
            "255.255.255.0",
            verify.read<15>(kStaticNetmaskKey, "missing").c_str());
        TEST_ASSERT_EQUAL_STRING(
            "10.0.0.2", verify.read<15>(kStaticDnsKey, "missing").c_str());
    }

    // Seed the keys through NVS directly: the reader must find them without
    // going through write_configuration_data().
    {
        Nvs<NvsMode::ReadWrite> seed{kNamespace};
        seed.write(kStaticIpEnabledKey, false);
        seed.write(kDhcpEnabledKey, true);
        seed.write(kStaticIpKey, static_string<15>{"172.16.0.5"});
        seed.write(kStaticGatewayKey, static_string<15>{"172.16.0.1"});
        seed.write(kStaticNetmaskKey, static_string<15>{"255.255.0.0"});
        seed.write(kStaticDnsKey, static_string<15>{"172.16.0.2"});
    }

    const auto read_back = read_configuration_data();
    TEST_ASSERT_FALSE(read_back.addressing_.static_ip_enabled_);
    TEST_ASSERT_TRUE(read_back.addressing_.dhcp_enabled_);
    TEST_ASSERT_EQUAL_STRING("172.16.0.5",
                             read_back.addressing_.static_ip_.c_str());
    TEST_ASSERT_EQUAL_STRING("172.16.0.1",
                             read_back.addressing_.static_gateway_.c_str());
    TEST_ASSERT_EQUAL_STRING("255.255.0.0",
                             read_back.addressing_.static_netmask_.c_str());
    TEST_ASSERT_EQUAL_STRING("172.16.0.2",
                             read_back.addressing_.static_dns_.c_str());
}

TEST_CASE("configuration data: station credentials use their NVS keys",
          "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    set_station_credentials(written, "OfficeWiFi", "office-secret");
    write_configuration_data(written);

    {
        Nvs<NvsMode::Read> verify{kNamespace};
        TEST_ASSERT_EQUAL_STRING("OfficeWiFi",
                                 verify.read<32>(kStaSsid, "missing").c_str());
        TEST_ASSERT_EQUAL_STRING("office-secret",
                                 verify.read<64>(kStaPass, "missing").c_str());
    }

    // Seed the keys through NVS directly: the reader must find them without
    // going through write_configuration_data().
    {
        Nvs<NvsMode::ReadWrite> seed{kNamespace};
        seed.write(kStaSsid, static_string<32>{"SeededNetwork"});
        seed.write(kStaPass, static_string<64>{"seeded-secret"});
    }

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_STRING("SeededNetwork",
                             read_back.wifi_.station_.ssid.data());
    TEST_ASSERT_EQUAL_STRING("seeded-secret",
                             read_back.wifi_.station_.password.data());
}

TEST_CASE("configuration data: AP settings use their NVS keys",
          "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    written.wifi_.access_point_.channel = 11;
    written.wifi_.access_point_.visibility = SsidVisibility::hidden;
    write_configuration_data(written);

    {
        Nvs<NvsMode::Read> verify{kNamespace};
        TEST_ASSERT_EQUAL_UINT8(
            11, verify.read<std::uint8_t>(kApChannel, std::uint8_t{99}));
        // The client limit is fixed, so it is never written.
        TEST_ASSERT_EQUAL_UINT8(
            99, verify.read<std::uint8_t>(kApMaxConnections, std::uint8_t{99}));
        TEST_ASSERT_EQUAL_UINT8(
            0, verify.read<std::uint8_t>(kApVisibility, std::uint8_t{99}));
    }

    // Seed the keys through NVS directly: the reader must find them without
    // going through write_configuration_data().
    {
        Nvs<NvsMode::ReadWrite> seed{kNamespace};
        seed.write(kApChannel, std::uint8_t{7});
        // An older firmware could have stored a different client limit; the
        // reader must ignore it and report the fixed one.
        seed.write(kApMaxConnections, std::uint8_t{5});
        seed.write(kApVisibility,
                   static_cast<std::uint8_t>(SsidVisibility::visible));
    }

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_UINT8(7, read_back.wifi_.access_point_.channel);
    TEST_ASSERT_EQUAL_UINT8(1, read_back.wifi_.access_point_.max_connections);
    TEST_ASSERT_TRUE(read_back.wifi_.access_point_.visibility ==
                     SsidVisibility::visible);
}

// --- Sensor name helpers ----------------------------------------------------

namespace {

using thermo::espidfcpp::format_device_id;
using thermo::espidfcpp::OnewireDeviceId;
using thermo::logic::effective_sensor_name;
using thermo::logic::kOnewireDeviceIdHexLength;
using thermo::logic::kSensorNameMaxLength;
using thermo::logic::normalize_sensor_name;
using thermo::logic::parse_device_id;
using thermo::logic::SensorNameMapping;
using thermo::logic::SensorNameMappings;
using thermo::logic::trim_ascii_spaces;
using thermo::utility::static_vector;

OnewireDeviceId make_device_id(
    std::initializer_list<std::uint8_t> bytes) noexcept
{
    assert(bytes.size() == OnewireDeviceId{}.size());
    OnewireDeviceId device_id{};
    std::size_t index = 0;
    for (const std::uint8_t byte : bytes) {
        device_id[index++] = static_cast<std::byte>(byte);
    }
    return device_id;
}

}  // namespace

TEST_CASE("configuration data: a ROM ID formats as uppercase hex",
          "[configuration]")
{
    const OnewireDeviceId device_id =
        make_device_id({0x00, 0x0A, 0x28, 0xFF, 0x01, 0x9B, 0x00, 0x7F});

    const auto text = format_device_id(device_id);
    TEST_ASSERT_EQUAL_UINT(kOnewireDeviceIdHexLength, text.size());
    TEST_ASSERT_EQUAL_STRING("000A28FF019B007F", text.c_str());
}

TEST_CASE("configuration data: a formatted ROM ID parses back",
          "[configuration]")
{
    const OnewireDeviceId device_id =
        make_device_id({0x28, 0xFF, 0x64, 0xA1, 0xB2, 0x16, 0x03, 0xC4});

    const auto parsed = parse_device_id("28FF64A1B21603C4");
    TEST_ASSERT_TRUE(parsed.has_value());
    TEST_ASSERT_EQUAL_MEMORY(device_id.data(), parsed->data(),
                             device_id.size());

    // Lower-case hex is the same ID.
    const auto lower = parse_device_id("28ff64a1b21603c4");
    TEST_ASSERT_TRUE(lower.has_value());
    TEST_ASSERT_EQUAL_MEMORY(device_id.data(), lower->data(), device_id.size());

    TEST_ASSERT_TRUE(format_device_id(*parsed) == "28FF64A1B21603C4");
}

TEST_CASE("configuration data: a malformed ROM ID text does not parse",
          "[configuration]")
{
    TEST_ASSERT_TRUE(!parse_device_id("").has_value());
    TEST_ASSERT_TRUE(!parse_device_id("28FF64A1").has_value());
    TEST_ASSERT_TRUE(!parse_device_id("28FF64A1B21603C4FF").has_value());
    // Right length, but 'G' is not a hex digit.
    TEST_ASSERT_TRUE(!parse_device_id("28FF64A1B21603CG").has_value());
    TEST_ASSERT_TRUE(!parse_device_id("28FF64A1B21603C ").has_value());
}

TEST_CASE("configuration data: trimming removes only ASCII spaces",
          "[configuration]")
{
    TEST_ASSERT_TRUE(trim_ascii_spaces("") == "");
    TEST_ASSERT_TRUE(trim_ascii_spaces("    ") == "");
    TEST_ASSERT_TRUE(trim_ascii_spaces("  outside  ") == "outside");
    TEST_ASSERT_TRUE(trim_ascii_spaces("a b") == "a b");
    // Tabs and non-breaking spaces are not ASCII spaces.
    TEST_ASSERT_TRUE(trim_ascii_spaces("\toutside\t") == "\toutside\t");
}

TEST_CASE("configuration data: an empty name reads as the ROM ID",
          "[configuration]")
{
    const OnewireDeviceId device_id =
        make_device_id({0x28, 0xFF, 0x64, 0xA1, 0xB2, 0x16, 0x03, 0xC4});

    SensorNameMapping mapping{};
    mapping.device_id_ = device_id;
    TEST_ASSERT_EQUAL_STRING("28FF64A1B21603C4",
                             effective_sensor_name(mapping).c_str());

    mapping.sensor_name_ = "    ";
    TEST_ASSERT_EQUAL_STRING("28FF64A1B21603C4",
                             effective_sensor_name(mapping).c_str());

    mapping.sensor_name_ = "  Outside  ";
    TEST_ASSERT_EQUAL_STRING("Outside", effective_sensor_name(mapping).c_str());
}

TEST_CASE("configuration data: normalizing a name trims and defaults",
          "[configuration]")
{
    const OnewireDeviceId device_id =
        make_device_id({0x28, 0xFF, 0x64, 0xA1, 0xB2, 0x16, 0x03, 0xC4});

    TEST_ASSERT_EQUAL_STRING("28FF64A1B21603C4",
                             normalize_sensor_name(device_id, "").c_str());
    TEST_ASSERT_EQUAL_STRING("28FF64A1B21603C4",
                             normalize_sensor_name(device_id, "   ").c_str());
    TEST_ASSERT_EQUAL_STRING(
        "Outside", normalize_sensor_name(device_id, "  Outside  ").c_str());
    // A name at maximum capacity is not truncated.
    TEST_ASSERT_EQUAL_UINT(
        thermo::logic::kSensorNameMaxLength,
        normalize_sensor_name(device_id, "abcdefghijklmnopqrstuvwxyz012345")
            .size());
}

// --- Sensor name persistence ------------------------------------------------

namespace {

constexpr char kSensorNamesKey[] = "sensor_names";

// The documented blob size: one count byte plus three maximum-size records.
using SensorNamesBlob =
    static_vector<std::byte, 1 + 3 * (thermo::espidfcpp::kOnewireDeviceIdBytes +
                                      1 + kSensorNameMaxLength)>;

void append_device_id(SensorNamesBlob& blob, OnewireDeviceId const& device_id)
{
    for (const std::byte byte : device_id) {
        blob.push_back(byte);
    }
}

void append_name(SensorNamesBlob& blob, std::string_view name)
{
    blob.push_back(std::byte{static_cast<std::uint8_t>(name.size())});
    for (const char character : name) {
        blob.push_back(static_cast<std::byte>(character));
    }
}

void seed_sensor_names(SensorNamesBlob const& blob)
{
    Nvs<NvsMode::ReadWrite> nvs(kNamespace);
    nvs.write(kSensorNamesKey, blob);
}

OnewireDeviceId const kFirstDevice =
    make_device_id({0x28, 0xFF, 0x64, 0xA1, 0xB2, 0x16, 0x03, 0xC4});
OnewireDeviceId const kSecondDevice =
    make_device_id({0x28, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77});
OnewireDeviceId const kThirdDevice =
    make_device_id({0x28, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07});

}  // namespace

TEST_CASE("configuration data: sensor name mappings round trip",
          "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    written.sensor_name_mappings_.push_back(
        SensorNameMapping{kFirstDevice, "Garage"});
    written.sensor_name_mappings_.push_back(
        SensorNameMapping{kSecondDevice, "Kitchen window"});
    write_configuration_data(written);

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_UINT(2, read_back.sensor_name_mappings_.size());
    TEST_ASSERT_EQUAL_MEMORY(
        kFirstDevice.data(),
        read_back.sensor_name_mappings_[0].device_id_.data(),
        kFirstDevice.size());
    TEST_ASSERT_EQUAL_MEMORY(
        kSecondDevice.data(),
        read_back.sensor_name_mappings_[1].device_id_.data(),
        kSecondDevice.size());
    TEST_ASSERT_EQUAL_STRING(
        "Garage", read_back.sensor_name_mappings_[0].sensor_name_.c_str());
    TEST_ASSERT_EQUAL_STRING(
        "Kitchen window",
        read_back.sensor_name_mappings_[1].sensor_name_.c_str());
}

TEST_CASE("configuration data: a blank sensor name reads as the ROM ID",
          "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    written.sensor_name_mappings_.push_back(
        SensorNameMapping{kFirstDevice, thermo::logic::SensorName{}});
    write_configuration_data(written);

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_UINT(1, read_back.sensor_name_mappings_.size());
    TEST_ASSERT_EQUAL_STRING(
        "28FF64A1B21603C4",
        read_back.sensor_name_mappings_[0].sensor_name_.c_str());
}

TEST_CASE("configuration data: surrounding spaces are trimmed on read",
          "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    written.sensor_name_mappings_.push_back(
        SensorNameMapping{kFirstDevice, "  outside  "});
    write_configuration_data(written);

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_UINT(1, read_back.sensor_name_mappings_.size());
    TEST_ASSERT_EQUAL_STRING(
        "outside", read_back.sensor_name_mappings_[0].sensor_name_.c_str());
}

TEST_CASE("configuration data: three maximum-size mappings round trip",
          "[configuration]")
{
    erase_configuration_keys();

    constexpr char kMaxName[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    static_assert(sizeof(kMaxName) - 1 == kSensorNameMaxLength);

    ConfigurationData written;
    written.sensor_name_mappings_.push_back(
        SensorNameMapping{kFirstDevice, kMaxName});
    written.sensor_name_mappings_.push_back(
        SensorNameMapping{kSecondDevice, "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"});
    written.sensor_name_mappings_.push_back(
        SensorNameMapping{kThirdDevice, "cccccccccccccccccccccccccccccccc"});
    write_configuration_data(written);

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_UINT(3, read_back.sensor_name_mappings_.size());
    TEST_ASSERT_EQUAL_STRING(
        kMaxName, read_back.sensor_name_mappings_[0].sensor_name_.c_str());
    TEST_ASSERT_EQUAL_STRING(
        "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
        read_back.sensor_name_mappings_[1].sensor_name_.c_str());
    TEST_ASSERT_EQUAL_STRING(
        "cccccccccccccccccccccccccccccccc",
        read_back.sensor_name_mappings_[2].sensor_name_.c_str());
}

TEST_CASE("configuration data: a missing sensor name key reads no mappings",
          "[configuration]")
{
    erase_configuration_keys();

    const auto read_back = read_configuration_data();
    TEST_ASSERT_TRUE(read_back.sensor_name_mappings_.empty());
}

TEST_CASE("configuration data: a malformed sensor name blob reads no mappings",
          "[configuration]")
{
    struct Case {
        char const* description;
        SensorNamesBlob blob;
    };

    SensorNamesBlob too_many;
    too_many.push_back(std::byte{0x04});

    SensorNamesBlob truncated_id;
    truncated_id.push_back(std::byte{0x01});
    truncated_id.push_back(std::byte{0x28});
    truncated_id.push_back(std::byte{0xFF});

    SensorNamesBlob trailing;
    trailing.push_back(std::byte{0x01});
    append_device_id(trailing, kFirstDevice);
    append_name(trailing, "One");
    trailing.push_back(std::byte{0x00});

    SensorNamesBlob duplicate;
    duplicate.push_back(std::byte{0x02});
    append_device_id(duplicate, kFirstDevice);
    append_name(duplicate, "One");
    append_device_id(duplicate, kFirstDevice);
    append_name(duplicate, "Two");

    SensorNamesBlob truncated_name;
    truncated_name.push_back(std::byte{0x01});
    append_device_id(truncated_name, kFirstDevice);
    truncated_name.push_back(std::byte{0x05});
    truncated_name.push_back(std::byte{'a'});

    const Case cases[] = {
        {"count above capacity", too_many}, {"truncated ROM ID", truncated_id},
        {"trailing bytes", trailing},       {"duplicate ROM ID", duplicate},
        {"truncated name", truncated_name},
    };

    for (const Case& test_case : cases) {
        erase_configuration_keys();
        seed_sensor_names(test_case.blob);
        const auto read_back = read_configuration_data();
        TEST_ASSERT_TRUE_MESSAGE(read_back.sensor_name_mappings_.empty(),
                                 test_case.description);
    }
}
