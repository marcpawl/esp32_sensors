// Tests for configuration persistence (§5.2).
//
// The namespace's keys are erased before every case so the cases neither depend
// on each other nor on data left by an earlier run. `read_configuration_data()`
// creates the namespace itself, so cases do not need to pre-create it. The
// cases run on both the host (`linux`) and the ESP32-S3 executor.
//
// Coverage:
//
//   * an empty namespace returning the empty-string defaults and remaining
//     openable in read mode;
//   * a write/read round trip and replacement of stored values;
//   * empty strings and strings at each field's maximum capacity.

#include "logic/configuration_data.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "nvs.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>

#include "espidfcpp/nvs.hpp"
#include "unity.h"

namespace {

using thermo::espidfcpp::Nvs;
using thermo::espidfcpp::NvsMode;
using thermo::logic::ConfigurationData;
using thermo::logic::read_configuration_data;
using thermo::logic::write_configuration_data;

constexpr char kNamespace[] = "thermo_cfg";
constexpr char kApSsid[] = "ap_ssid";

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

}  // namespace

// --- Reading ----------------------------------------------------------------

TEST_CASE("configuration data: an empty namespace reads as empty strings",
          "[configuration]")
{
    erase_configuration_keys();

    const auto data = read_configuration_data();
    TEST_ASSERT_TRUE(data.ap_ssid.empty());
    TEST_ASSERT_TRUE(data.ap_password.empty());

    // The read must leave the namespace present and openable in Read mode.
    Nvs<NvsMode::Read> verify{kNamespace};
    TEST_ASSERT_EQUAL_STRING("fallback",
                             verify.read<32>(kApSsid, "fallback").c_str());
}

// --- Writing ----------------------------------------------------------------

TEST_CASE("configuration data: write and read round trip", "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    written.ap_ssid = "ThermoSetup";
    written.ap_password = "setup1234";
    write_configuration_data(written);

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_STRING("ThermoSetup", read_back.ap_ssid.c_str());
    TEST_ASSERT_EQUAL_STRING("setup1234", read_back.ap_password.c_str());
}

TEST_CASE("configuration data: a second write replaces stored values",
          "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    written.ap_ssid = "first-ssid";
    written.ap_password = "first-password";
    write_configuration_data(written);

    written.ap_ssid = "second-ssid";
    written.ap_password = "second-password";
    write_configuration_data(written);

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_STRING("second-ssid", read_back.ap_ssid.c_str());
    TEST_ASSERT_EQUAL_STRING("second-password", read_back.ap_password.c_str());
}

TEST_CASE("configuration data: empty strings round trip", "[configuration]")
{
    erase_configuration_keys();

    const ConfigurationData written;
    write_configuration_data(written);

    const auto read_back = read_configuration_data();
    TEST_ASSERT_TRUE(read_back.ap_ssid.empty());
    TEST_ASSERT_TRUE(read_back.ap_password.empty());
}

TEST_CASE("configuration data: maximum-capacity strings round trip",
          "[configuration]")
{
    erase_configuration_keys();

    ConfigurationData written;
    for (std::size_t i = 0; i < written.ap_ssid.capacity(); ++i) {
        written.ap_ssid.push_back('a');
    }
    for (std::size_t i = 0; i < written.ap_password.capacity(); ++i) {
        written.ap_password.push_back('p');
    }
    write_configuration_data(written);

    const auto read_back = read_configuration_data();
    TEST_ASSERT_EQUAL_UINT(written.ap_ssid.size(), read_back.ap_ssid.size());
    TEST_ASSERT_EQUAL_UINT(written.ap_password.size(),
                           read_back.ap_password.size());
    TEST_ASSERT_EQUAL_STRING(written.ap_ssid.c_str(),
                             read_back.ap_ssid.c_str());
    TEST_ASSERT_EQUAL_STRING(written.ap_password.c_str(),
                             read_back.ap_password.c_str());
}
