// Configuration data (§5).
#include "logic/configuration_data.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "espidfcpp/nvs.hpp"
#include "espidfcpp/wifi_types.hpp"
#include "logic/application.hpp"
#include "utility/static_vector.hpp"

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
constexpr char kStaticIpEnabled[] = "static_en";
constexpr char kDhcpEnabled[] = "dhcp_en";
constexpr char kStaticIp[] = "static_ip";
constexpr char kStaticGateway[] = "static_gw";
constexpr char kStaticNetmask[] = "static_mask";
constexpr char kStaticDns[] = "static_dns";
constexpr char kNtpHost[] = "ntp_host";
constexpr char kDestination[] = "dest_url";
constexpr char kPollInterval[] = "interval_s";
constexpr char kAutoUpdate[] = "auto_update";
constexpr char kSensorNames[] = "sensor_names";

// §5.2 sensor name storage: one blob holding every mapping.
//   byte 0:            mapping count
//   per mapping:       8 ROM ID bytes, 1 name length, then the name bytes
constexpr std::size_t kMaxSensorNamesBlobBytes =
    1 + espidfcpp::kMaxDs18b20Devices *
            (espidfcpp::kOnewireDeviceIdBytes + 1 + kSensorNameMaxLength);
using SensorNamesBlob =
    utility::static_vector<std::byte, kMaxSensorNamesBlobBytes>;

constexpr char kAccessPointSsid_default[] = "thermo";
constexpr char kAccessPointPassword_default[] = "thermo12";

// Value of one hex digit, or -1 when `c` is not a hex digit.
constexpr int hex_value(char c) noexcept
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

SensorNamesBlob serialize_mappings(SensorNameMappings const& mappings) noexcept
{
    SensorNamesBlob blob;
    blob.push_back(std::byte{static_cast<std::uint8_t>(mappings.size())});
    for (const SensorNameMapping& mapping : mappings) {
        for (const std::byte byte : mapping.device_id_) {
            blob.push_back(byte);
        }
        const SensorName name = effective_sensor_name(mapping);
        blob.push_back(std::byte{static_cast<std::uint8_t>(name.size())});
        for (const char character : name) {
            blob.push_back(static_cast<std::byte>(character));
        }
    }
    return blob;
}

// A corrupt blob must not crash the config page, so it is discarded whole.
SensorNameMappings discard_mappings(char const* reason) noexcept
{
    ESP_LOGW(kTag, "ignoring %s: %s", kSensorNames, reason);
    return {};
}

SensorNameMappings deserialize_mappings(SensorNamesBlob const& blob) noexcept
{
    std::size_t offset = 0;
    if (blob.empty()) {
        return discard_mappings("empty blob");
    }
    const std::size_t count = std::to_integer<std::size_t>(blob[offset]);
    ++offset;
    if (count > espidfcpp::kMaxDs18b20Devices) {
        return discard_mappings("too many mappings");
    }

    SensorNameMappings mappings;
    for (std::size_t index = 0; index < count; ++index) {
        if (blob.size() - offset < espidfcpp::kOnewireDeviceIdBytes) {
            return discard_mappings("truncated ROM ID");
        }
        SensorNameMapping mapping{};
        for (std::byte& byte : mapping.device_id_) {
            byte = blob[offset];
            ++offset;
        }
        for (const SensorNameMapping& earlier : mappings) {
            if (earlier.device_id_ == mapping.device_id_) {
                return discard_mappings("duplicate ROM ID");
            }
        }
        if (offset == blob.size()) {
            return discard_mappings("missing name length");
        }
        const std::size_t length = std::to_integer<std::size_t>(blob[offset]);
        ++offset;
        if (length > kSensorNameMaxLength || blob.size() - offset < length) {
            return discard_mappings("truncated name");
        }
        for (std::size_t position = 0; position < length; ++position) {
            mapping.sensor_name_.push_back(static_cast<char>(
                std::to_integer<unsigned int>(blob[offset + position])));
        }
        offset += length;
        // Trim surrounding spaces and turn a blank name into the ROM ID, so
        // the page, the payload, and NVS all agree on the effective name.
        mapping.sensor_name_ = effective_sensor_name(mapping);
        mappings.push_back(mapping);
    }
    if (offset != blob.size()) {
        return discard_mappings("trailing bytes");
    }
    return mappings;
}

}  // namespace

std::optional<espidfcpp::OnewireDeviceId> parse_device_id(
    std::string_view text) noexcept
{
    if (text.size() != kOnewireDeviceIdHexLength) {
        return std::nullopt;
    }

    espidfcpp::OnewireDeviceId device_id{};
    for (std::size_t index = 0; index < device_id.size(); ++index) {
        const int high = hex_value(text[2 * index]);
        const int low = hex_value(text[2 * index + 1]);
        if (high < 0 || low < 0) {
            return std::nullopt;
        }
        device_id[index] = static_cast<std::byte>((high << 4) | low);
    }
    return device_id;
}

std::string_view trim_ascii_spaces(std::string_view text) noexcept
{
    while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
    }
    while (!text.empty() && text.back() == ' ') {
        text.remove_suffix(1);
    }
    return text;
}

SensorName effective_sensor_name(SensorNameMapping const& mapping) noexcept
{
    const std::string_view name(mapping.sensor_name_.data(),
                                mapping.sensor_name_.size());
    const std::string_view trimmed = trim_ascii_spaces(name);
    if (trimmed.empty()) {
        return SensorName{espidfcpp::format_device_id(mapping.device_id_)};
    }
    return SensorName{trimmed};
}

SensorName normalize_sensor_name(espidfcpp::OnewireDeviceId const& device_id,
                                 std::string_view value) noexcept
{
    const std::string_view trimmed = trim_ascii_spaces(value);
    if (trimmed.empty()) {
        return SensorName{espidfcpp::format_device_id(device_id)};
    }
    assert(trimmed.size() <= kSensorNameMaxLength);
    return SensorName{trimmed};
}

ConfigurationData read_configuration_data() noexcept
{
    {
        // Create the NVS namespace if it does not exist. This is a no-op if it
        // already exists; the handle closes (and commits) at the end of scope.
        espidfcpp::Nvs<espidfcpp::NvsMode::ReadWrite> nvs(kNamespace);
    }

    ConfigurationData data;
    espidfcpp::Nvs<espidfcpp::NvsMode::Read> nvs(kNamespace);
    if (const auto blob = nvs.read_opt<SensorNamesBlob>(kSensorNames)) {
        data.sensor_name_mappings_ = deserialize_mappings(*blob);
    }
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
    data.addressing_.static_ip_enabled_ =
        nvs.read<bool>(kStaticIpEnabled, data.addressing_.static_ip_enabled_);
    data.addressing_.dhcp_enabled_ =
        nvs.read<bool>(kDhcpEnabled, data.addressing_.dhcp_enabled_);
    data.addressing_.static_ip_ =
        nvs.read<espidfcpp::kMaxIpv4TextLength>(kStaticIp, "");
    data.addressing_.static_gateway_ =
        nvs.read<espidfcpp::kMaxIpv4TextLength>(kStaticGateway, "");
    data.addressing_.static_netmask_ =
        nvs.read<espidfcpp::kMaxIpv4TextLength>(kStaticNetmask, "");
    data.addressing_.static_dns_ =
        nvs.read<espidfcpp::kMaxIpv4TextLength>(kStaticDns, "");
    data.connectivity_.ntp_host =
        nvs.read<kMaxNtpHostLength>(kNtpHost, kDefaultNtpHost);
    data.connectivity_.destination =
        nvs.read<kMaxDestinationLength>(kDestination, kDefaultDestination);
    const std::uint32_t poll_interval =
        nvs.read<std::uint32_t>(kPollInterval, kDefaultPollIntervalSeconds);
    if (is_valid_poll_interval(poll_interval)) {
        data.connectivity_.poll_interval_seconds = poll_interval;
    } else {
        ESP_LOGW(kTag, "ignoring invalid %s=%u", kPollInterval,
                 static_cast<unsigned int>(poll_interval));
        data.connectivity_.poll_interval_seconds = kDefaultPollIntervalSeconds;
    }
    data.auto_update_ = nvs.read<bool>(kAutoUpdate, data.auto_update_);
    return data;
}

void write_configuration_fields(const ConfigurationData& data,
                                const ConfigurationFields& fields) noexcept
{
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
            case ConfigurationField::kStaticIpEnabled:
                nvs.write(kStaticIpEnabled,
                          data.addressing_.static_ip_enabled_);
                break;
            case ConfigurationField::kDhcpEnabled:
                nvs.write(kDhcpEnabled, data.addressing_.dhcp_enabled_);
                break;
            case ConfigurationField::kStaticIp:
                nvs.write(kStaticIp, data.addressing_.static_ip_);
                break;
            case ConfigurationField::kStaticGateway:
                nvs.write(kStaticGateway, data.addressing_.static_gateway_);
                break;
            case ConfigurationField::kStaticNetmask:
                nvs.write(kStaticNetmask, data.addressing_.static_netmask_);
                break;
            case ConfigurationField::kStaticDns:
                nvs.write(kStaticDns, data.addressing_.static_dns_);
                break;
            case ConfigurationField::kNtpHost:
                nvs.write(kNtpHost, data.connectivity_.ntp_host);
                break;
            case ConfigurationField::kDestination:
                nvs.write(kDestination, data.connectivity_.destination);
                break;
            case ConfigurationField::kPollInterval:
                nvs.write(kPollInterval,
                          data.connectivity_.poll_interval_seconds);
                break;
            case ConfigurationField::kAutoUpdate:
                nvs.write(kAutoUpdate, data.auto_update_);
                break;
            case ConfigurationField::kSensorNames:
                nvs.write(kSensorNames,
                          serialize_mappings(data.sensor_name_mappings_));
                break;
        }
    }
}

void write_configuration_data(const ConfigurationData& data) noexcept
{
    ConfigurationFields all;
    for (std::size_t index = 0; index < kConfigurationFieldCount; ++index) {
        all.push_back(static_cast<ConfigurationField>(index));
    }
    write_configuration_fields(data, all);
}

}  // namespace thermo::logic
