// Persisted configuration data (§5).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop

// NOLINTEND

#include <cstddef>
#include <cstdint>

#include "espidfcpp/wifi_types.hpp"
#include "utility/static_vector.hpp"

namespace thermo::logic {

struct ConfigurationData {
    using AccessPoint = espidfcpp::AccessPointConfig;
    using Station = espidfcpp::StationConfig;

    struct WiFi {
        AccessPoint access_point_;
        Station station_;
    } wifi_;
};

// The persisted, editable fields in page order. The config page, the
// submission parser, and the NVS writer all key their per-field data off this
// enum.
enum class ConfigurationField : std::uint8_t {
    kAccessPointSsid,
    kAccessPointPassword,
    kAccessPointChannel,
    kAccessPointVisibility,
    kStationSsid,
    kStationPassword,
};

// Number of values in `ConfigurationField`.
inline constexpr std::size_t kConfigurationFieldCount = 6;

// A set of fields, at most one entry per field.
using ConfigurationFields =
    thermo::utility::static_vector<ConfigurationField,
                                   kConfigurationFieldCount>;

// Number of clients the SoftAP serves. Configure mode is deliberately limited
// to one client: the HTTP server handles one request at a time, and the config
// page reads and rewrites one configuration.
inline constexpr std::uint8_t kAccessPointClientLimit = 1;

[[nodiscard]] ConfigurationData read_configuration_data() noexcept;

// Writes every field.
void write_configuration_data(const ConfigurationData& data) noexcept;

// Writes only `fields`, leaving every other NVS key untouched. The config page
// posts only changed fields, so its save path uses this overload.
void write_configuration_fields(const ConfigurationData& data,
                                const ConfigurationFields& fields) noexcept;

}  // namespace thermo::logic
