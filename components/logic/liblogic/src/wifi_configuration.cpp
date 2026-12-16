// Maps persisted credentials onto the ESP-IDF C++ WiFi radio.
#include "logic/wifi_configuration.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#include "esp_log.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>

#include "espidfcpp/wifi_types.hpp"
#include "logic/connection_policy.hpp"

namespace thermo::logic {
namespace {

constexpr char const* kTag = "wifi_configuration";

enum class CredentialFit : std::uint8_t { invalid = 0, valid };

[[nodiscard]] constexpr CredentialFit credential_fit(
    ConfigurationData const& data) noexcept
{
    auto const& wifi = data.wifi_;
    if (wifi.access_point_.ssid.size() > espidfcpp::kMaxSsidLength ||
        wifi.access_point_.password.size() > espidfcpp::kMaxPasswordLength ||
        wifi.station_.ssid.size() > espidfcpp::kMaxSsidLength ||
        wifi.station_.password.size() > espidfcpp::kMaxPasswordLength) {
        return CredentialFit::invalid;
    }
    return CredentialFit::valid;
}

void log_failure(char const* operation, esp_err_t err) noexcept
{
    ESP_LOGE(kTag, "%s failed: %s", operation, esp_err_to_name(err));
}

}  // namespace

esp_err_t configure_wifi(espidfcpp::WifiRadio& radio,
                         ConfigurationData const& data) noexcept
{
    if (credential_fit(data) == CredentialFit::invalid) {
        ESP_LOGE(kTag, "stored credentials exceed the driver field limits");
        return ESP_ERR_INVALID_ARG;
    }

    radio.init();

    // Configure mode keeps the station interface enabled even without stored
    // credentials, so a later test never needs a mode change that would drop
    // the AP.
    esp_err_t err = radio.enable_station();
    if (err != ESP_OK) {
        log_failure("enable_station", err);
        return err;
    }

    err = radio.start_ap(data.wifi_.access_point_);
    if (err != ESP_OK) {
        log_failure("start_ap", err);
        return err;
    }

    auto const& station = data.wifi_.station_;
    ConnectionSettings const settings{
        .static_ip_enabled = data.addressing_.static_ip_enabled_,
        .dhcp_enabled = data.addressing_.dhcp_enabled_,
    };
    if (!station_should_start(
            station.ssid_presence() == espidfcpp::SsidPresence::present,
            settings)) {
        return ESP_OK;
    }

    espidfcpp::StationConfig station_config = station;
    station_config.addressing = {};
    if (settings.static_ip_enabled) {
        station_config.addressing.mode = espidfcpp::AddressingMode::static_ip;
        station_config.addressing.ip = data.addressing_.static_ip_;
        station_config.addressing.gateway = data.addressing_.static_gateway_;
        station_config.addressing.netmask = data.addressing_.static_netmask_;
        station_config.addressing.dns = data.addressing_.static_dns_;
    }

    err = radio.start_station(station_config);
    if (err != ESP_OK) {
        log_failure("start_station", err);
    }
    return err;
}

}  // namespace thermo::logic
