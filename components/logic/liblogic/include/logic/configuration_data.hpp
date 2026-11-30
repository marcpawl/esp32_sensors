// Persisted configuration data (§5).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop

// NOLINTEND

#include "espidfcpp/wifi_types.hpp"

namespace thermo::logic {

struct ConfigurationData {
    using AccessPoint = espidfcpp::AccessPointConfig;
    using Station = espidfcpp::StationConfig;

    struct WiFi {
        AccessPoint access_point_;
        Station station_;
    } wifi_;
};

ConfigurationData read_configuration_data();
void write_configuration_data(const ConfigurationData& data);

}  // namespace thermo::logic
