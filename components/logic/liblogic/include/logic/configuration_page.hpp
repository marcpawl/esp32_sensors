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
#include <optional>
#include <string_view>

#include "logic/configuration_data.hpp"
#include "logic/configuration_validation.hpp"
#include "utility/static_string.hpp"

namespace thermo::logic::configuration_page {

// Largest page the firmware's HTTP server can send. `Application` sizes its
// `HttpServer` from this value, so the handler's response buffer and the
// renderer's output type are the same.
inline constexpr std::size_t kPageCapacity = 4096;

using Page = thermo::utility::static_string<kPageCapacity>;

// Renders `GET /`: the configuration form, prefilled with `data`. `errors` is
// empty on a normal load and carries the per-field messages after a rejected
// `POST /config`.
void render_form(ConfigurationData const& data,
                 ConfigurationErrors const& errors, Page& out);

// Renders the page returned by a successful `POST /config`: it says the device
// is rebooting, offers a link back to the form, and asks the browser to return
// to it after 60 seconds.
void render_saved(Page& out);

// The form field name for `field` ("ap_ssid", "ap_channel", ...). The renderer
// and the submission parser share this mapping, so the names cannot drift.
[[nodiscard]] std::string_view form_field_name(
    ConfigurationField field) noexcept;

// The reverse of `form_field_name`, or `std::nullopt` for a name the form does
// not define.
[[nodiscard]] std::optional<ConfigurationField> configuration_field_from_name(
    std::string_view name) noexcept;

}  // namespace thermo::logic::configuration_page
