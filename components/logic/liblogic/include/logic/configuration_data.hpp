// Persisted configuration data (§5).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop

// NOLINTEND

#include <cstddef>
#include <cstdint>

#include "espidfcpp/ds18b20.hpp"
#include "espidfcpp/http_server.hpp"
#include "espidfcpp/http_server_types.hpp"
#include "espidfcpp/task.hpp"
#include "espidfcpp/wifi_types.hpp"
#include "utility/static_vector.hpp"
#include "utility/static_string.hpp"

namespace thermo::logic {

// Longest NTP host name the form and NVS accept.
inline constexpr std::size_t kMaxNtpHostLength = 64;

// Longest destination URL. Matches the form field the HTTP server accepts.
inline constexpr std::size_t kMaxDestinationLength = 1024;

inline constexpr char kDefaultNtpHost[] = "time.nrc.ca";

// Placeholder Sheets receiver URL. It is a valid URL but not a real
// deployment, so it doubles as the "not configured" marker the connectivity
// test and the config page can recognise.
inline constexpr char kDefaultDestination[] =
    "https://script.google.com/macros/s/DEPLOYMENT_ID/exec";

inline constexpr size_t kSensorNameMaxLength = 32;

// In UTF-8.
using SensorName = utility::static_string<kSensorNameMaxLength>;

struct SensorNameMapping {
    espidfcpp::OnewireDeviceId device_id_;
    SensorName sensor_name_;
};

using SensorNameMappings = utility::static_vector<SensorNameMapping, espidfcpp::kMaxDs18b20Devices>;

struct ConfigurationData {
    using AccessPoint = espidfcpp::AccessPointConfig;
    using Station = espidfcpp::StationConfig;

    struct WiFi {
        AccessPoint access_point_;
        Station station_;
    } wifi_;

    // Connectivity targets used by the test button and, later, RUN-mode
    // uploads and time sync.
    struct Connectivity {
        utility::static_string<kMaxNtpHostLength> ntp_host{kDefaultNtpHost};
        utility::static_string<kMaxDestinationLength> destination{
            kDefaultDestination};
    } connectivity_;

    SensorNameMappings sensor_name_mappings_;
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
    kNtpHost,
    kDestination,
};

// Number of values in `ConfigurationField`.
inline constexpr std::size_t kConfigurationFieldCount = 8;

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
