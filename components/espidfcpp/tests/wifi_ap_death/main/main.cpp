// On-target death test for the SoftAP liveness monitor.
//
// Starts a real AP, waits for it to settle, then calls `esp_wifi_stop()`
// directly: that is what an external hostapd/driver death looks like to the
// wrapper. The monitor must abort with "SoftAP stopped unexpectedly". If it
// does not, print a fail sentinel after a bounded delay so test.py ends.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#include "esp_log.h"
#include "esp_wifi.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <cstdio>

#include "espidfcpp/nvs.hpp"
#include "espidfcpp/task.hpp"
#include "espidfcpp/wifi.hpp"

namespace {

constexpr char kTag[] = "wifi_ap_death";

thermo::espidfcpp::AccessPointConfig make_config()
{
    thermo::espidfcpp::AccessPointConfig config;
    config.ssid = "wifi-ap-death";
    config.password = "thermo1234";
    config.channel = 1;
    config.max_connections = 1;
    config.visibility = thermo::espidfcpp::SsidVisibility::visible;
    return config;
}

}  // namespace

extern "C" void app_main(void)
{
    thermo::espidfcpp::Nvs<thermo::espidfcpp::NvsMode::Read>::init_nvs_flash();

    thermo::espidfcpp::WifiRadio radio;
    radio.init();
    if (radio.start_ap(make_config()) != ESP_OK) {
        ESP_LOGE(kTag, "start_ap failed");
        std::printf("WIFI_AP_DEATH: NO ABORT\n");
        std::fflush(stdout);
        return;
    }
    radio.wait_until_ap_ready();
    ESP_LOGI(kTag, "AP ready; stopping the driver behind the wrapper");
    std::printf("WIFI_AP_DEATH: ready\n");
    std::fflush(stdout);

    // This posts AP_STOP through the real driver. The monitor must abort here.
    esp_err_t const error = esp_wifi_stop();
    if (error != ESP_OK) {
        ESP_LOGE(kTag, "esp_wifi_stop failed: %s", esp_err_to_name(error));
    }

    // Only reached when the monitor did not abort.
    thermo::espidfcpp::vTaskDelay(std::chrono::seconds{5});
    std::printf("WIFI_AP_DEATH: NO ABORT\n");
    std::fflush(stdout);
}
