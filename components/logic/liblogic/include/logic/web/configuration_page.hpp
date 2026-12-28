// HTML rendering for the configuration page (§5.1.1, §6).
//
// Part of the `liblogic` component: the page is built from the
// board-independent `ConfigurationData` and validation result, so the renderer
// is pure and the host tests exercise the same output the firmware serves.
//
// The response body is written into a fixed-capacity `Page`; nothing allocates.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "espidfcpp/ds18b20.hpp"
#include "espidfcpp/http_server_types.hpp"
#include "logic/configuration_data.hpp"
#include "logic/configuration_validation.hpp"
#include "utility/static_string.hpp"

namespace thermo::logic::configuration_page {

// Largest page the firmware's HTTP server can send. `Application` sizes its
// `HttpServer` from this value, so the handler's response buffer and the
// renderer's output type are the same.
inline constexpr std::size_t kPageCapacity = espidfcpp::kHttpBodyBytes;

using Page = thermo::utility::static_string<kPageCapacity>;

// How long a browser may cache the script asset. The form loads it with a
// version query derived from the script's contents, so a firmware update
// changes the URL instead of waiting this lifetime out.
inline constexpr std::uint32_t kScriptMaxAgeSeconds = 300;

// Prefix of a sensor name input name: `sensor_name_` followed by the ROM ID
// text. Every row posts `ConfigurationField::kSensorNames`, so these names are
// deliberately absent from `ConfigurationField`.
inline constexpr std::string_view kSensorNameFieldPrefix = "sensor_name_";

// The JavaScript asset served at `/config.js`. It is a string constant rather
// than a generated file so the host tests and the firmware serve the same
// bytes, and so the renderer stays allocation-free.
[[nodiscard]] std::string_view script() noexcept;

// Renders `GET /`: the configuration form, prefilled with `data`. `errors` is
// empty on a normal load and carries the per-field messages after a rejected
// `POST /config`. `readings` is the latest 1-Wire scan: each sensor row's
// status and temperature are classified against it. When `sensor_error` is
// set, the Temperature sensors section also shows an error alert. A sensor
// absent from `readings` still renders as not detected. `render_sequence`
// identifies this render on the page, matching the number the web
// layer logs for the same response, so a screen can be told apart
// from a stale or cached copy.
void render_form(ConfigurationData const& data,
                 ConfigurationErrors const& errors,
                 espidfcpp::Ds18b20Readings const& readings,
                 std::uint32_t render_sequence, Page& out,
                 std::optional<espidfcpp::Ds18b20Error> sensor_error =
                     std::nullopt) noexcept;

// Renders the page returned by a successful `POST /config`: it says the device
// is rebooting, offers a link back to the form, and asks the browser to return
// to it after 60 seconds. `render_sequence` is this render's number,
// as in `render_form`.
void render_saved(std::uint32_t render_sequence, Page& out) noexcept;

// The form field name for `field` ("ap_ssid", "ap_channel", ...). The renderer
// and the submission parser share this mapping, so the names cannot drift.
[[nodiscard]] constexpr std::string_view form_field_name(
    ConfigurationField field) noexcept;

// The reverse of `form_field_name`, or `std::nullopt` for a name the form does
// not define.
[[nodiscard]] constexpr std::optional<ConfigurationField>
configuration_field_from_name(std::string_view name) noexcept;

namespace detail {

inline constexpr std::string_view kFieldNames[kConfigurationFieldCount] = {
    "ap_ssid",      "ap_password",    "ap_channel",     "ap_visibility",
    "sta_ssid",     "sta_password",   "static_enabled", "dhcp_enabled",
    "static_ip",    "static_gateway", "static_netmask", "static_dns",
    "ntp_host",     "dest_url",       "interval_s",     "auto_update",
    "sensor_names",
};

}  // namespace detail

constexpr std::string_view form_field_name(ConfigurationField field) noexcept
{
    const auto index = static_cast<std::size_t>(field);
    if (index >= kConfigurationFieldCount) {
        return {};
    }
    return detail::kFieldNames[index];
}

constexpr std::optional<ConfigurationField> configuration_field_from_name(
    std::string_view name) noexcept
{
    for (std::size_t index = 0; index < kConfigurationFieldCount; ++index) {
        if (detail::kFieldNames[index] == name) {
            return static_cast<ConfigurationField>(index);
        }
    }
    return std::nullopt;
}

}  // namespace thermo::logic::configuration_page
