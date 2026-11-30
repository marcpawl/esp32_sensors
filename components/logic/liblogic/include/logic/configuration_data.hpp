// Persisted configuration data (§5).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop

// NOLINTEND

#include "utility/static_string.hpp"

namespace thermo::logic {

struct ConfigurationData {
    struct WiFi {
        struct AccessPoint {
            utility::static_string<32> ssid;
            utility::static_string<64> password;
        } access_point_;

        struct Station {
            utility::static_string<32> ssid;
            utility::static_string<64> password;
        } station_;
    } wifi_;
};

ConfigurationData read_configuration_data();
void write_configuration_data(const ConfigurationData& data);

}  // namespace thermo::logic
