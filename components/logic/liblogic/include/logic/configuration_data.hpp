// Persisted configuration data (§5).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop

// NOLINTEND

#include "utility/static_string.hpp"

namespace thermo::logic {

struct ConfigurationData {
    utility::static_string<32> ap_ssid;
    utility::static_string<64> ap_password;
};

ConfigurationData read_configuration_data();
void write_configuration_data(const ConfigurationData& data);

}  // namespace thermo::logic
