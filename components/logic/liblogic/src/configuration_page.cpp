// Configuration page rendering (§5.1.1, §6).
//
// Pure string building: the renderer touches no hardware, reads no NVS, and
// allocates nothing, so the firmware and `test_configuration_page.cpp` exercise
// exactly the same output.
#include "logic/configuration_page.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <charconv>
#include <string_view>

#include <cstddef>
#include <cstdint>

#include "espidfcpp/wifi_types.hpp"

namespace thermo::logic::configuration_page {
namespace {

constexpr std::string_view kFieldNames[kConfigurationFieldCount] = {
    "ap_ssid",       "ap_password", "ap_channel",   "ap_max_connections",
    "ap_visibility", "sta_ssid",    "sta_password",
};

constexpr char kVisible[] = "visible";
constexpr char kHidden[] = "hidden";

template<std::size_t N>
std::string_view view(thermo::utility::static_string<N> const& text) noexcept
{
    return std::string_view(text.c_str(), text.size());
}

// Escapes the characters that would break out of HTML text or an attribute
// value. SSIDs and passwords are user input, so they are never emitted raw.
void append_escaped(Page& out, std::string_view text)
{
    for (const char c : text) {
        switch (c) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '"':
                out += "&quot;";
                break;
            case '\'':
                out += "&#39;";
                break;
            default:
                out.push_back(c);
                break;
        }
    }
}

void append_uint(Page& out, std::uint8_t value)
{
    char buffer[4];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    out.append(buffer, static_cast<std::size_t>(result.ptr - buffer));
}

std::string_view error_for(ConfigurationErrors const& errors,
                           ConfigurationField field)
{
    for (const auto& error : errors) {
        if (error.field == field) {
            return error.message;
        }
    }
    return {};
}

// Emits the inline message for `field`, or nothing when it is valid.
void append_field_error(Page& out, ConfigurationErrors const& errors,
                        ConfigurationField field)
{
    const std::string_view message = error_for(errors, field);
    if (message.empty()) {
        return;
    }
    out += R"html(<p class="error" role="alert">)html";
    append_escaped(out, message);
    out += "</p>\n";
}

void append_visibility(Page& out, ConfigurationData const& data,
                       ConfigurationErrors const& errors)
{
    const bool hidden = data.wifi_.access_point_.visibility ==
                        espidfcpp::SsidVisibility::hidden;
    out += R"html(<label for="ap_visibility">Access point visibility</label>
<select id="ap_visibility" name="ap_visibility">
<option value="visible")html";
    if (!hidden) {
        out += " selected";
    }
    out += R"html(>Visible</option>
<option value="hidden")html";
    if (hidden) {
        out += " selected";
    }
    out += R"html(>Hidden</option>
</select>
)html";
    append_field_error(out, errors, ConfigurationField::kAccessPointVisibility);
}

}  // namespace

std::string_view form_field_name(ConfigurationField field) noexcept
{
    const auto index = static_cast<std::size_t>(field);
    if (index >= kConfigurationFieldCount) {
        return {};
    }
    return kFieldNames[index];
}

std::optional<ConfigurationField> configuration_field_from_name(
    std::string_view name) noexcept
{
    for (std::size_t index = 0; index < kConfigurationFieldCount; ++index) {
        if (kFieldNames[index] == name) {
            return static_cast<ConfigurationField>(index);
        }
    }
    return std::nullopt;
}

void render_form(ConfigurationData const& data,
                 ConfigurationErrors const& errors, Page& out)
{
    const auto& access_point = data.wifi_.access_point_;
    const auto& station = data.wifi_.station_;

    out += R"html(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Thermo configuration</title>
<style>
body{font-family:system-ui,sans-serif;margin:2rem;max-width:40rem}
label{display:block;margin-top:.75rem}
input,select{width:100%;padding:.4rem;box-sizing:border-box}
.error{color:#b00020;margin:.25rem 0 0}
fieldset{margin-top:1rem}
button{margin-top:1.5rem;padding:.5rem 1.5rem}
</style>
</head>
<body>
<main>
<h1>Thermo configuration</h1>
<form id="config" method="post" action="/config">
)html";

    out += R"html(<fieldset>
<legend>Access point</legend>
<label for="ap_ssid">SSID</label>
<input id="ap_ssid" name="ap_ssid" type="text" maxlength="32" required value=")html";
    append_escaped(out, view(access_point.ssid));
    out += R"html(">
)html";
    append_field_error(out, errors, ConfigurationField::kAccessPointSsid);

    out += R"html(<label for="ap_password">Password</label>
<input id="ap_password" name="ap_password" type="password" minlength="8" maxlength="63" required value=")html";
    append_escaped(out, view(access_point.password));
    out += R"html(">
)html";
    append_field_error(out, errors, ConfigurationField::kAccessPointPassword);

    out += R"html(<label for="ap_channel">Channel</label>
<input id="ap_channel" name="ap_channel" type="number" min=")html";
    append_uint(out, kMinWifiChannel);
    out += R"html(" max=")html";
    append_uint(out, kMaxWifiChannel);
    out += R"html(" required value=")html";
    append_uint(out, access_point.channel);
    out += R"html(">
)html";
    append_field_error(out, errors, ConfigurationField::kAccessPointChannel);

    out += R"html(<label for="ap_max_connections">Maximum clients</label>
<input id="ap_max_connections" name="ap_max_connections" type="number" min=")html";
    append_uint(out, kMinAccessPointConnections);
    out += R"html(" max=")html";
    append_uint(out, kMaxAccessPointConnections);
    out += R"html(" required value=")html";
    append_uint(out, access_point.max_connections);
    out += R"html(">
)html";
    append_field_error(out, errors,
                       ConfigurationField::kAccessPointMaxConnections);

    append_visibility(out, data, errors);

    out += R"html(</fieldset>
<fieldset>
<legend>Station</legend>
<p>Leave the station SSID empty to run without a Wi-Fi station.</p>
<label for="sta_ssid">SSID</label>
<input id="sta_ssid" name="sta_ssid" type="text" maxlength="32" value=")html";
    append_escaped(out, view(station.ssid));
    out += R"html(">
)html";
    append_field_error(out, errors, ConfigurationField::kStationSsid);

    out += R"html(<label for="sta_password">Password</label>
<input id="sta_password" name="sta_password" type="password" minlength="8" maxlength="63" value=")html";
    append_escaped(out, view(station.password));
    out += R"html(">
)html";
    append_field_error(out, errors, ConfigurationField::kStationPassword);

    out += R"html(</fieldset>
<button type="submit">Save</button>
</form>
<script>
(function () {
  'use strict';
  var form = document.getElementById('config');
  if (!form) { return; }
  form.addEventListener('submit', function (event) {
    var stationSsid = form.elements.namedItem('sta_ssid');
    var stationPassword = form.elements.namedItem('sta_password');
    if (stationPassword) { stationPassword.setCustomValidity(''); }
    if (stationSsid && stationPassword && stationSsid.value.length &&
        stationPassword.value.length > 0 && stationPassword.value.length < 8) {
      event.preventDefault();
      stationPassword.setCustomValidity(
          'A station password must be 8-63 characters.');
      stationPassword.reportValidity();
      return;
    }

    // Post only the fields the user changed: the server treats an absent field
    // as "keep the current value".
    var changedForm = document.createElement('form');
    changedForm.method = 'post';
    changedForm.action = '/config';
    var changed = 0;
    for (var i = 0; i < form.elements.length; ++i) {
      var field = form.elements[i];
      if (!field.name) { continue; }
      var initial = field.type === 'checkbox' ? field.defaultChecked
                                               : field.defaultValue;
      var current = field.type === 'checkbox' ? field.checked : field.value;
      if (current === initial) { continue; }
      var hidden = document.createElement('input');
      hidden.type = 'hidden';
      hidden.name = field.name;
      hidden.value = field.value;
      changedForm.appendChild(hidden);
      changed += 1;
    }
    event.preventDefault();
    if (changed === 0) {
      alert('No changes to save.');
      return;
    }
    document.body.appendChild(changedForm);
    changedForm.submit();
  });
}());
</script>
</main>
</body>
</html>
)html";
}

void render_saved(Page& out)
{
    out += R"html(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta http-equiv="refresh" content="60; url=/">
<title>Configuration saved</title>
<style>
body{font-family:system-ui,sans-serif;margin:2rem;max-width:40rem}
.button{display:inline-block;margin-top:1rem;padding:.5rem 1.5rem;
background:#0b5;color:#fff;text-decoration:none;border-radius:.25rem}
</style>
</head>
<body>
<main>
<h1>Configuration saved</h1>
<p>The new settings were written to NVS. The device is rebooting now.</p>
<p><a class="button" href="/">Refresh</a></p>
</main>
</body>
</html>
)html";
}

}  // namespace thermo::logic::configuration_page
