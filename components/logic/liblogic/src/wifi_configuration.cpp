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
    if (station.ssid_presence() == espidfcpp::SsidPresence::absent) {
        return ESP_OK;
    }

    err = radio.start_station(station);
    if (err != ESP_OK) {
        log_failure("start_station", err);
    }
    return err;
}

}  // namespace thermo::logic
