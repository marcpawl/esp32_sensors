// Configuration validation rules (§5.1.1).
//
// Pure functions: no NVS access and no ESP-IDF dependency, so the same rules
// run on the chip and in the host tests (`test_configuration_validation.cpp`).
#include "logic/configuration_validation.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>

#include "espidfcpp/wifi_types.hpp"

namespace thermo::logic {
namespace {

constexpr std::string_view kSsidRange = "SSID must be 1-32 characters";
constexpr std::string_view kStationSsidRange =
    "Station SSID must be at most 32 characters";
constexpr std::string_view kPasswordRange = "Password must be 8-63 characters";
constexpr std::string_view kChannelRange = "Channel must be 1-13";
constexpr std::string_view kConnectionsRange = "Max connections must be 1-4";
constexpr std::string_view kVisibilityRange =
    "Visibility must be visible or hidden";

void add_error(ConfigurationErrors& errors, ConfigurationField field,
               std::string_view message) noexcept
{
    // One error per field and no more entries than fields, so this cannot
    // overflow; `try_push_back` keeps that explicit rather than asserting.
    errors.try_push_back(ConfigurationError{field, message});
}

[[nodiscard]] bool visible(espidfcpp::SsidVisibility value) noexcept
{
    return value == espidfcpp::SsidVisibility::visible ||
           value == espidfcpp::SsidVisibility::hidden;
}

}  // namespace

ConfigurationValidationResult validate_configuration(
    ConfigurationData const& data) noexcept
{
    ConfigurationValidationResult result;

    const auto& access_point = data.wifi_.access_point_;
    if (access_point.ssid.empty()) {
        add_error(result.errors, ConfigurationField::kAccessPointSsid,
                  kSsidRange);
    }
    if (access_point.password.size() < espidfcpp::kMinPasswordLength ||
        access_point.password.size() > espidfcpp::kMaxPasswordLength) {
        add_error(result.errors, ConfigurationField::kAccessPointPassword,
                  kPasswordRange);
    }
    if (access_point.channel < kMinWifiChannel ||
        access_point.channel > kMaxWifiChannel) {
        add_error(result.errors, ConfigurationField::kAccessPointChannel,
                  kChannelRange);
    }
    if (access_point.max_connections < kMinAccessPointConnections ||
        access_point.max_connections > kMaxAccessPointConnections) {
        add_error(result.errors, ConfigurationField::kAccessPointMaxConnections,
                  kConnectionsRange);
    }
    if (!visible(access_point.visibility)) {
        add_error(result.errors, ConfigurationField::kAccessPointVisibility,
                  kVisibilityRange);
    }

    const auto& station = data.wifi_.station_;
    if (station.ssid.size() > espidfcpp::kMaxSsidLength) {
        add_error(result.errors, ConfigurationField::kStationSsid,
                  kStationSsidRange);
    }
    // An empty SSID means "no station", so the password is optional. A
    // configured station (or a non-empty password left behind) must still be a
    // valid WPA2 passphrase.
    if (!station.ssid.empty() || !station.password.empty()) {
        if (station.password.size() < espidfcpp::kMinPasswordLength ||
            station.password.size() > espidfcpp::kMaxPasswordLength) {
            add_error(result.errors, ConfigurationField::kStationPassword,
                      kPasswordRange);
        }
    }

    return result;
}

}  // namespace thermo::logic
