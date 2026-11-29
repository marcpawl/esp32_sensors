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
constexpr char kApSsid[] = "ap_ssid";
constexpr char kApPass[] = "ap_pass";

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
    data.ap_ssid = nvs.read<32>(kApSsid, "");
    data.ap_password = nvs.read<64>(kApPass, "");
    return data;
}

void write_configuration_data(const ConfigurationData& data)
{
    espidfcpp::Nvs<espidfcpp::NvsMode::ReadWrite> nvs(kNamespace);
    nvs.write(kApSsid, data.ap_ssid);
    nvs.write(kApPass, data.ap_password);
    // ~Nvs() commits ReadWrite handles on scope exit.
}

}  // namespace thermo::logic
