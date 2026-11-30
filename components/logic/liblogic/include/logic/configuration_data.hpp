// Persisted configuration data (§5).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop

// NOLINTEND

#include "espidfcpp/wifi_types.hpp"
#include "utility/static_string.hpp"

namespace thermo::logic {

struct ConfigurationData {
    using AccessPoint = espidfcpp::AccessPointConfig;

    struct WiFi {
        AccessPoint access_point_;

        struct Station {
            utility::static_string<32> ssid;
            utility::static_string<64> password;
        } station_;
    } wifi_;
};

ConfigurationData read_configuration_data();
void write_configuration_data(const ConfigurationData& data);

}  // namespace thermo::logic
