// Configuration data (§5).
#include "logic/configuration_data.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>
#include <cstdint>

#include "espidfcpp/nvs.hpp"
#include "espidfcpp/wifi_types.hpp"
#include "logic/application.hpp"

namespace thermo::logic {

namespace {

constexpr char const* const kTag = "configuration_data";
// §5.2 NVS namespace and keys. They must match the firmware's stored config.
constexpr char kNamespace[] = "thermo_cfg";
constexpr char kAccessPointSsid[] = "ap_ssid";
constexpr char kAccessPointPassword[] = "ap_pass";
constexpr char kAccessPointChannel[] = "ap_channel";
constexpr char kAccessPointVisibility[] = "ap_visibility";
constexpr char kStationSsid[] = "sta_ssid";
constexpr char kStationPassword[] = "sta_pass";
constexpr char kNtpHost[] = "ntp_host";
constexpr char kDestination[] = "dest_url";

constexpr char kAccessPointSsid_default[] = "thermo";
constexpr char kAccessPointPassword_default[] = "thermo12";

}  // namespace

ConfigurationData read_configuration_data() noexcept
{
    // TODO(AI!) read sensor_name_mappings_
    {
        // Create the NVS namespace if it does not exist. This is a no-op if it
        // already exists; the handle closes (and commits) at the end of scope.
        espidfcpp::Nvs<espidfcpp::NvsMode::ReadWrite> nvs(kNamespace);
    }

    ConfigurationData data;
    espidfcpp::Nvs<espidfcpp::NvsMode::Read> nvs(kNamespace);
    data.wifi_.access_point_.ssid =
        nvs.read<32>(kAccessPointSsid, kAccessPointSsid_default);
    ESP_LOGD(kTag, "read %s=%s", kAccessPointSsid,
             data.wifi_.access_point_.ssid.c_str());
    data.wifi_.access_point_.password =
        nvs.read<64>(kAccessPointPassword, kAccessPointPassword_default);
    data.wifi_.access_point_.channel = nvs.read<std::uint8_t>(
        kAccessPointChannel, data.wifi_.access_point_.channel);
    // Configure mode serves a single client, so the limit is not persisted or
    // user-editable; ignore any value left by an older firmware.
    data.wifi_.access_point_.max_connections = kAccessPointClientLimit;
    data.wifi_.access_point_.visibility =
        static_cast<espidfcpp::SsidVisibility>(nvs.read<std::uint8_t>(
            kAccessPointVisibility,
            static_cast<std::uint8_t>(data.wifi_.access_point_.visibility)));
    data.wifi_.station_.ssid =
        nvs.read<espidfcpp::kMaxSsidLength>(kStationSsid, "");
    data.wifi_.station_.password =
        nvs.read<espidfcpp::kMaxPasswordLength + 1>(kStationPassword, "");
    data.connectivity_.ntp_host =
        nvs.read<kMaxNtpHostLength>(kNtpHost, kDefaultNtpHost);
    data.connectivity_.destination =
        nvs.read<kMaxDestinationLength>(kDestination, kDefaultDestination);
    return data;
}

void write_configuration_fields(const ConfigurationData& data,
                                const ConfigurationFields& fields) noexcept
{
    // TODO(AI!) write sensor_name_mappings_

    espidfcpp::Nvs<espidfcpp::NvsMode::ReadWrite> nvs(kNamespace);
    for (const ConfigurationField field : fields) {
        switch (field) {
            case ConfigurationField::kAccessPointSsid:
                nvs.write(kAccessPointSsid, data.wifi_.access_point_.ssid);
                ESP_LOGD(kTag, "write %s=%s", kAccessPointSsid,
                         data.wifi_.access_point_.ssid.c_str());
                break;
            case ConfigurationField::kAccessPointPassword:
                nvs.write(kAccessPointPassword,
                          data.wifi_.access_point_.password);
                break;
            case ConfigurationField::kAccessPointChannel:
                nvs.write(kAccessPointChannel,
                          data.wifi_.access_point_.channel);
                break;
            case ConfigurationField::kAccessPointVisibility:
                nvs.write(kAccessPointVisibility,
                          static_cast<std::uint8_t>(
                              data.wifi_.access_point_.visibility));
                break;
            case ConfigurationField::kStationSsid:
                nvs.write(kStationSsid, data.wifi_.station_.ssid);
                break;
            case ConfigurationField::kStationPassword:
                nvs.write(kStationPassword, data.wifi_.station_.password);
                break;
            case ConfigurationField::kNtpHost:
                nvs.write(kNtpHost, data.connectivity_.ntp_host);
                break;
            case ConfigurationField::kDestination:
                nvs.write(kDestination, data.connectivity_.destination);
                break;
        }
    }
}

void write_configuration_data(const ConfigurationData& data) noexcept
{
    // TODO(AI!) write sensor_name_mappings_

    ConfigurationFields all;
    for (std::size_t index = 0; index < kConfigurationFieldCount; ++index) {
        all.push_back(static_cast<ConfigurationField>(index));
    }
    write_configuration_fields(data, all);
}

}  // namespace thermo::logic
