// Wi-Fi Access Point bring-up for Configure mode (§3.2).
#include "wifi_ap.hpp"
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_ip_addr.h"
#include "esp_wifi.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstring>

#include "constants.hpp"
#include "espidfcpp/wifi_types.hpp"

namespace thermo {
namespace {

constexpr const char* kTag = "wifi_ap";

bool g_stack_initialized = false;
esp_netif_t* g_ap_netif = nullptr;

// Points the AP netif at its static address so the DHCP server hands out
// clients from 172.168.99.x. The server must be stopped before the address
// changes and is restarted on the new subnet.
void configure_ap_address(esp_netif_t* netif) noexcept
{
    esp_err_t err = esp_netif_dhcps_stop(netif);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
        ESP_ERROR_CHECK(err);
    }
    esp_netif_ip_info_t ip{};
    ip.ip.addr = ESP_IP4TOADDR(172, 168, 99, 1);
    ip.gw.addr = ESP_IP4TOADDR(172, 168, 99, 1);
    ip.netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0);
    ESP_ERROR_CHECK(esp_netif_set_ip_info(netif, &ip));
    ESP_ERROR_CHECK(esp_netif_dhcps_start(netif));
}

void ensure_netif_and_events() noexcept
{
    if (!g_stack_initialized) {
        ESP_ERROR_CHECK(esp_netif_init());
        ESP_ERROR_CHECK(esp_event_loop_create_default());
        g_stack_initialized = true;
    }
    if (g_ap_netif == nullptr) {
        g_ap_netif = esp_netif_create_default_wifi_ap();
        configure_ap_address(g_ap_netif);
    }
}

}  // namespace

esp_err_t WifiAp::start(const Config& cfg) noexcept
{
    ensure_netif_and_events();

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "esp_wifi_init failed: %s", esp_err_to_name(err));
        return err;
    }

    wifi_config_t wifi_cfg = {};
    // Copy the configured SSID/password into the fixed-size Wi-Fi structs.
    std::strncpy(reinterpret_cast<char*>(wifi_cfg.ap.ssid), cfg.ap_ssid.c_str(),
                 sizeof(wifi_cfg.ap.ssid) - 1);
    wifi_cfg.ap.ssid_len = static_cast<std::uint8_t>(cfg.ap_ssid.size());
    std::strncpy(reinterpret_cast<char*>(wifi_cfg.ap.password),
                 cfg.ap_pass.c_str(), sizeof(wifi_cfg.ap.password) - 1);
    wifi_cfg.ap.max_connection = 4;
    wifi_cfg.ap.authmode =
        cfg.ap_pass.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    wifi_cfg.ap.channel = 1;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi_cfg));
    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(kTag, "esp_wifi_start failed: %s", esp_err_to_name(err));
        return err;
    }
    started_ = true;
    ESP_LOGI(kTag, "SoftAP '%s' started", cfg.ap_ssid.c_str());
    return ESP_OK;
}

IpAddressText WifiAp::ip_address() const noexcept
{
    if (g_ap_netif != nullptr) {
        esp_netif_ip_info_t ip{};
        if (esp_netif_get_ip_info(g_ap_netif, &ip) == ESP_OK) {
            return espidfcpp::format_ipv4_address(
                esp_ip4_addr1(&ip.ip), esp_ip4_addr2(&ip.ip),
                esp_ip4_addr3(&ip.ip), esp_ip4_addr4(&ip.ip));
        }
    }
    return IpAddressText("172.168.99.1");
}

}  // namespace thermo
