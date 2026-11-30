// Configuration data (§5).
#include "logic/configuration_data.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include "espidfcpp/nvs.hpp"

namespace thermo::logic {

namespace {

// §5.2 NVS namespace and keys. They must match the firmware's stored config.
constexpr char kNamespace[] = "thermo_cfg";
constexpr char kAccessPointSsid[] = "ap_ssid";
constexpr char kAccessPointPassword[] = "ap_pass";
constexpr char kStationSsid[] = "sta_ssid";
constexpr char kStationPassword[] = "sta_pass";

}  // namespace

ConfigurationData read_configuration_data()
{
    {
        // Create the NVS namespace if it does not exist. This is a no-op if it
        // already exists; the handle closes (and commits) at the end of scope.
        espidfcpp::Nvs<espidfcpp::NvsMode::ReadWrite> nvs(kNamespace);
    }

    ConfigurationData data;
    espidfcpp::Nvs<espidfcpp::NvsMode::Read> nvs(kNamespace);
    data.wifi_.access_point_.ssid = nvs.read<32>(kAccessPointSsid, "");
    data.wifi_.access_point_.password = nvs.read<64>(kAccessPointPassword, "");
    data.wifi_.station_.ssid = nvs.read<32>(kStationSsid, "");
    data.wifi_.station_.password = nvs.read<64>(kStationPassword, "");
    return data;
}

void write_configuration_data(const ConfigurationData& data)
{
    espidfcpp::Nvs<espidfcpp::NvsMode::ReadWrite> nvs(kNamespace);
    nvs.write(kAccessPointSsid, data.wifi_.access_point_.ssid);
    nvs.write(kAccessPointPassword, data.wifi_.access_point_.password);
    nvs.write(kStationSsid, data.wifi_.station_.ssid);
    nvs.write(kStationPassword, data.wifi_.station_.password);
}

}  // namespace thermo::logic
