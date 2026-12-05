// On-target case: a real SoftAP reaches the ready state the config page waits
// for. Chip-only: the host uses the deterministic driver stub in test_wifi.cpp.
#include "espidfcpp/wifi.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include "espidfcpp/nvs.hpp"
#include "unity.h"

namespace {

using thermo::espidfcpp::AccessPointConfig;
using thermo::espidfcpp::Nvs;
using thermo::espidfcpp::NvsMode;
using thermo::espidfcpp::SsidVisibility;
using thermo::espidfcpp::WifiRadio;

AccessPointConfig make_config()
{
    AccessPointConfig config;
    config.ssid = "thermo-live-test";
    config.password = "thermo1234";
    config.channel = 1;
    config.max_connections = 1;
    config.visibility = SsidVisibility::visible;
    return config;
}

}  // namespace

TEST_CASE("espidfcpp WifiRadio: a real SoftAP becomes ready",
          "[espidfcpp_wifi][live]")
{
    Nvs<NvsMode::Read>::init_nvs_flash();

    WifiRadio radio;
    radio.init();
    TEST_ASSERT_EQUAL(ESP_OK, radio.start_ap(make_config()));

    radio.wait_until_ap_ready();
    auto const address = radio.ap_ip_address();
    TEST_ASSERT_TRUE(address.has_value());
    TEST_ASSERT_EQUAL_STRING("172.168.99.1", address->c_str());

    TEST_ASSERT_EQUAL(ESP_OK, radio.stop_ap());
}
