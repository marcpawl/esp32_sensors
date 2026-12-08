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
//   * the station and AP-setting NVS keys in both read and write directions.

#include "logic/configuration_data.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "nvs.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>
#include <cstdint>
#include <cstring>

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
constexpr char kNtpHostKey[] = "ntp_host";
constexpr char kDestinationKey[] = "dest_url";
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
    TEST_ASSERT_EQUAL_STRING("time.nrc.ca",
                             data.connectivity_.ntp_host.c_str());
    TEST_ASSERT_EQUAL_STRING(thermo::logic::kDefaultDestination,
                             data.connectivity_.destination.c_str());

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
    TEST_ASSERT_EQUAL_STRING("fallback",
                             verify.read<64>(kNtpHostKey, "fallback").c_str());
    TEST_ASSERT_EQUAL_STRING(
        "fallback", verify.read<1024>(kDestinationKey, "fallback").c_str());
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
