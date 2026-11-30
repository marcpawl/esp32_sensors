// Configuration data (§5).
#include "logic/configuration_data.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <array>
#include <cstddef>
#include <cstdint>

#include "espidfcpp/nvs.hpp"
#include "espidfcpp/wifi_types.hpp"
#include "utility/static_string.hpp"

namespace thermo::logic {

namespace {

template<espidfcpp::NvsMode mode, std::size_t N>
void read_text(espidfcpp::Nvs<mode>& nvs, char const* key,
               std::array<char, N>& buffer)
{
    static_assert(N >= 1);
    buffer.fill('\0');
    auto const value = nvs.template read<N - 1>(key, "");
    if (value.size() != 0) {
        espidfcpp::copy_text(buffer, value.data());
    }
}

template<espidfcpp::NvsMode mode, std::size_t N>
void write_text(espidfcpp::Nvs<mode>& nvs, char const* key,
                std::array<char, N> const& buffer)
{
    static_assert(N >= 1);
    nvs.write(key, utility::static_string<N - 1>{buffer.data()});
}

// §5.2 NVS namespace and keys. They must match the firmware's stored config.
constexpr char kNamespace[] = "thermo_cfg";
constexpr char kAccessPointSsid[] = "ap_ssid";
constexpr char kAccessPointPassword[] = "ap_pass";
constexpr char kAccessPointChannel[] = "ap_channel";
constexpr char kAccessPointMaxConnections[] = "ap_max_clients";
constexpr char kAccessPointVisibility[] = "ap_visibility";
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
    data.wifi_.access_point_.channel = nvs.read<std::uint8_t>(
        kAccessPointChannel, data.wifi_.access_point_.channel);
    data.wifi_.access_point_.max_connections = nvs.read<std::uint8_t>(
        kAccessPointMaxConnections, data.wifi_.access_point_.max_connections);
    data.wifi_.access_point_.visibility =
        static_cast<espidfcpp::SsidVisibility>(nvs.read<std::uint8_t>(
            kAccessPointVisibility,
            static_cast<std::uint8_t>(data.wifi_.access_point_.visibility)));
    read_text(nvs, kStationSsid, data.wifi_.station_.ssid);
    read_text(nvs, kStationPassword, data.wifi_.station_.password);
    return data;
}

void write_configuration_data(const ConfigurationData& data)
{
    espidfcpp::Nvs<espidfcpp::NvsMode::ReadWrite> nvs(kNamespace);
    nvs.write(kAccessPointSsid, data.wifi_.access_point_.ssid);
    nvs.write(kAccessPointPassword, data.wifi_.access_point_.password);
    nvs.write(kAccessPointChannel, data.wifi_.access_point_.channel);
    nvs.write(kAccessPointMaxConnections,
              data.wifi_.access_point_.max_connections);
    nvs.write(kAccessPointVisibility,
              static_cast<std::uint8_t>(data.wifi_.access_point_.visibility));
    write_text(nvs, kStationSsid, data.wifi_.station_.ssid);
    write_text(nvs, kStationPassword, data.wifi_.station_.password);
}

}  // namespace thermo::logic
