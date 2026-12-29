// Configuration page rendering (§5.1.1, §6).
//
// Pure string building: the renderer touches no hardware, reads no NVS, and
// allocates nothing, so the firmware and `test_configuration_page.cpp` exercise
// exactly the same output.
#include "logic/web/configuration_page.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <string_view>

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "espidfcpp/wifi_types.hpp"
#include "logic/firmware_version.hpp"
#include "logic/sensor_configuration.hpp"
#include "logic/temp_format.hpp"
#include "utility/to_string.hpp"

namespace thermo::logic::configuration_page {
namespace {

template<std::size_t N>
[[nodiscard]] constexpr std::string_view view(
    thermo::utility::static_string<N> const& text) noexcept
{
    return std::string_view(text.c_str(), text.size());
}

// Escapes the characters that would break out of HTML text or an attribute
// value. SSIDs and passwords are user input, so they are never emitted raw.
constexpr void append_escaped(Page& out, std::string_view text) noexcept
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

[[nodiscard]] constexpr std::string_view error_for(
    ConfigurationErrors const& errors, ConfigurationField field) noexcept
{
    for (const auto& error : errors) {
        if (error.field == field) {
            return error.message;
        }
    }
    return {};
}

// Emits the inline message for `field`, or nothing when it is valid.
constexpr void append_field_error(Page& out, ConfigurationErrors const& errors,
                                  ConfigurationField field) noexcept
{
    const std::string_view message = error_for(errors, field);
    if (message.empty()) {
        return;
    }
    out += R"html(<p class="error" role="alert">)html";
    append_escaped(out, message);
    out += "</p>\n";
}

constexpr void append_visibility(Page& out, ConfigurationData const& data,
                                 ConfigurationErrors const& errors) noexcept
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

// Appends a string view without requiring a temporary C string.
constexpr void append_text(Page& out, std::string_view text) noexcept
{
    out.append(text.data(), text.size());
}

// Emits one labelled input row and its inline error. `attributes` is inserted
// verbatim before `value`, so the caller controls required/minlength/maxlength.
// A `reveal` row also gets a Show/Hide button; the script toggles the input
// between password and text without touching its value.
constexpr void append_input_field(Page& out, ConfigurationErrors const& errors,
                                  ConfigurationField field,
                                  std::string_view name, std::string_view label,
                                  std::string_view type,
                                  std::string_view attributes,
                                  std::string_view value,
                                  bool reveal = false) noexcept
{
    out += R"html(<label for=")html";
    append_text(out, name);
    out += R"html(">)html";
    append_text(out, label);
    out += R"html(</label>
<input id=")html";
    append_text(out, name);
    out += R"html(" name=")html";
    append_text(out, name);
    out += R"html(" type=")html";
    append_text(out, type);
    out += '"';
    if (!attributes.empty()) {
        out += ' ';
        append_text(out, attributes);
    }
    out += R"html( value=")html";
    append_escaped(out, value);
    out += R"html(">
)html";
    append_field_error(out, errors, field);
    if (reveal) {
        out += R"html(<button type="button" class="reveal" data-target=")html";
        append_text(out, name);
        out += R"html(" aria-pressed="false" aria-controls=")html";
        append_text(out, name);
        out += R"html(">Show</button>
)html";
    }
}

// Emits one checkbox row and its inline error. The page script posts the
// checkbox state as the literal "true" or "false" when it changes.
constexpr void append_toggle_field(Page& out, ConfigurationErrors const& errors,
                                   ConfigurationField field,
                                   std::string_view name,
                                   std::string_view label,
                                   bool checked) noexcept
{
    out += R"html(<label for=")html";
    append_text(out, name);
    out += R"html("><input id=")html";
    append_text(out, name);
    out += R"html(" name=")html";
    append_text(out, name);
    out += R"html(" type="checkbox" value="true")html";
    if (checked) {
        out += " checked";
    }
    out += '>';
    append_text(out, label);
    out += "</label>\n";
    append_field_error(out, errors, field);
}

constexpr void append_channel_field(Page& out,
                                    ConfigurationErrors const& errors,
                                    std::uint8_t channel) noexcept
{
    out += R"html(<label for="ap_channel">Channel</label>
<input id="ap_channel" name="ap_channel" type="number" min=")html";
    utility::append_uint(out, kMinWifiChannel);
    out += R"html(" max=")html";
    utility::append_uint(out, kMaxWifiChannel);
    out += R"html(" required value=")html";
    utility::append_uint(out, channel);
    out += R"html(">
)html";
    append_field_error(out, errors, ConfigurationField::kAccessPointChannel);
}

constexpr void append_document_start(Page& out) noexcept
{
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
input[type=checkbox]{width:auto;margin-right:.4rem}
.error{color:#b00020;margin:.25rem 0 0}
.fixed{margin:.5rem 0 0;color:#555}
fieldset{margin-top:1rem}
button{margin-top:1.5rem;padding:.5rem 1.5rem}
.reveal{width:auto;margin-top:.25rem;padding:.2rem .75rem}
table{width:100%;border-collapse:collapse}
th,td{text-align:left;padding:.3rem 0}
</style>
</head>
<body>
<main>
<h1>Thermo configuration</h1>
<form id="config" method="post" action="/config">
)html";
}

constexpr void append_access_point_section(
    Page& out, ConfigurationData const& data,
    ConfigurationErrors const& errors) noexcept
{
    const auto& access_point = data.wifi_.access_point_;

    out += R"html(<fieldset>
<legend>Access point</legend>
)html";
    append_input_field(out, errors, ConfigurationField::kAccessPointSsid,
                       "ap_ssid", "SSID", "text", R"(maxlength="32" required)",
                       view(access_point.ssid));
    append_input_field(out, errors, ConfigurationField::kAccessPointPassword,
                       "ap_password", "Password", "password",
                       R"(minlength="8" maxlength="63" required)",
                       view(access_point.password), /*reveal=*/true);
    append_channel_field(out, errors, access_point.channel);
    out += R"html(<p class="fixed">Clients: one at a time</p>
)html";
    append_visibility(out, data, errors);
    out += "</fieldset>\n";
}

constexpr void append_station_section(
    Page& out, ConfigurationData const& data,
    ConfigurationErrors const& errors) noexcept
{
    const auto& station = data.wifi_.station_;

    out += R"html(<fieldset>
<legend>Station</legend>
<p>Leave the station SSID empty to run without a Wi-Fi station.</p>
)html";
    append_input_field(out, errors, ConfigurationField::kStationSsid,
                       "sta_ssid", "SSID", "text", R"(maxlength="32")",
                       view(station.ssid));
    append_input_field(out, errors, ConfigurationField::kStationPassword,
                       "sta_password", "Password", "password",
                       R"(minlength="8" maxlength="63")",
                       view(station.password), /*reveal=*/true);
    out += "</fieldset>\n";

    const auto& addressing = data.addressing_;
    out += R"html(<fieldset>
<legend>Addressing</legend>
<p>Both toggles off means no Wi-Fi station. A static address must be reserved for this device or excluded from the router's DHCP pool; falling back to DHCP can change the sensor's source IP address.</p>
)html";
    append_toggle_field(out, errors, ConfigurationField::kStaticIpEnabled,
                        "static_enabled", "Use a static IP address",
                        addressing.static_ip_enabled_);
    append_toggle_field(out, errors, ConfigurationField::kDhcpEnabled,
                        "dhcp_enabled", "Enable DHCP",
                        addressing.dhcp_enabled_);
    append_input_field(out, errors, ConfigurationField::kStaticIp, "static_ip",
                       "Static IP", "text", R"(maxlength="15")",
                       view(addressing.static_ip_));
    append_input_field(out, errors, ConfigurationField::kStaticGateway,
                       "static_gateway", "Gateway", "text", R"(maxlength="15")",
                       view(addressing.static_gateway_));
    append_input_field(out, errors, ConfigurationField::kStaticNetmask,
                       "static_netmask", "Netmask", "text", R"(maxlength="15")",
                       view(addressing.static_netmask_));
    append_input_field(out, errors, ConfigurationField::kStaticDns,
                       "static_dns", "DNS server", "text", R"(maxlength="15")",
                       view(addressing.static_dns_));
    out += "</fieldset>\n";
}

constexpr void append_connectivity_section(
    Page& out, ConfigurationData const& data,
    ConfigurationErrors const& errors) noexcept
{
    const auto& connectivity = data.connectivity_;

    out += R"html(<fieldset>
<legend>Connectivity</legend>
<p>Used by the connection test and, later, uploads and time sync.</p>
)html";
    append_input_field(out, errors, ConfigurationField::kNtpHost, "ntp_host",
                       "NTP host", "text", R"(maxlength="64" required)",
                       view(connectivity.ntp_host));
    append_input_field(out, errors, ConfigurationField::kDestination,
                       "dest_url", "Destination URL", "url",
                       R"(maxlength="1024" required)",
                       view(connectivity.destination));
    out +=
        R"html(<button type="button" id="test-connectivity">Test connectivity</button>
<table id="test-results">
<thead><tr><th>Stage</th><th>Result</th></tr></thead>
<tbody>
<tr><th scope="row">Station</th><td id="test-station">not tested</td></tr>
<tr><th scope="row">NTP</th><td id="test-ntp">not tested</td></tr>
<tr><th scope="row">Destination</th><td id="test-destination">not tested</td></tr>
</tbody>
</table>
)html";
    out += "</fieldset>\n";
}

constexpr void append_updates_section(Page& out) noexcept
{
    out += R"html(<fieldset>
<legend>Firmware</legend>
<p>Running version: <code id="firmware-version">)html";
    append_text(out, kFirmwareVersion);
    out += R"html(</code></p>
<button type="button" id="update-firmware">Update firmware</button>
<p id="update-status" role="status" aria-live="polite">Not checked</p>
</fieldset>
)html";
}

constexpr void append_polling_section(
    Page& out, ConfigurationData const& data,
    ConfigurationErrors const& errors) noexcept
{
    const std::uint32_t current = data.connectivity_.poll_interval_seconds;
    const std::uint32_t selected =
        is_valid_poll_interval(current) ? current : kDefaultPollIntervalSeconds;

    out += R"html(<fieldset>
<legend>Polling</legend>
<label for="interval_s">Polling interval</label>
<select id="interval_s" name="interval_s">
)html";
    for (const PollIntervalChoice& choice : kPollIntervalChoices) {
        out += R"html(<option value=")html";
        utility::append_uint(out, choice.seconds);
        out += '"';
        if (choice.seconds == selected) {
            out += " selected";
        }
        out += '>';
        append_text(out, choice.label);
        out += "</option>\n";
    }
    out += R"html(</select>
)html";
    append_field_error(out, errors, ConfigurationField::kPollInterval);
    append_toggle_field(
        out, errors, ConfigurationField::kAutoUpdate, "auto_update",
        "Update firmware automatically after upload", data.auto_update_);
    out += "</fieldset>\n";
}

// Why a detected sensor gave no temperature, as displayed status
// text. The leading glyph is part of every status text, so the
// meaning never depends on colour alone.
[[nodiscard]] constexpr std::string_view unreadable_text(
    espidfcpp::TemperatureReadError error) noexcept
{
    switch (error) {
        case espidfcpp::TemperatureReadError::kNoPresenceBeforeConversion:
            return "⚠ Detected — presence lost";
        case espidfcpp::TemperatureReadError::kScratchpadNoResponse:
            return "⚠ Detected — no response";
        case espidfcpp::TemperatureReadError::kScratchpadBadCrc:
            return "⚠ Detected — CRC mismatch";
    }
    return {};
}

[[nodiscard]] constexpr espidfcpp::TemperatureSensorReading const* find_reading(
    espidfcpp::OnewireDeviceId const& device_id,
    espidfcpp::Ds18b20Readings const& readings) noexcept
{
    const auto found =
        std::ranges::find_if(readings, [&device_id](const auto& reading) {
            return reading.device_id_ == device_id;
        });
    return found == readings.end() ? nullptr : &*found;
}

// The ROM ID is fixed text (a `<code>` cell); only the name is editable, for
// detected and not-detected sensors alike — a known sensor that is absent
// from this scan may be plugged back in and must keep its name. The input
// name is the shared `sensor_name_` prefix plus the uppercase ROM ID, so
// the parser can map a posted field back to its mapping. Both values are
// user visible and the name is user input, so both are escaped. Slots no
// known sensor has ever used render as placeholder rows with no input, so
// they post nothing. Status and temperature come from `readings`, the
// latest scan; the temperature shows only for a readable detection.
constexpr void append_sensor_name_mappings_section(
    Page& out, SensorNameMappings const& data,
    ConfigurationErrors const& errors,
    espidfcpp::Ds18b20Readings const& readings, std::uint32_t render_sequence,
    std::optional<espidfcpp::Ds18b20Error> sensor_error) noexcept
{
    out += R"html(<fieldset>
<legend>Temperature sensors</legend>
)html";
    out += "<p>Render #";
    utility::append_uint(out, render_sequence);
    out += "</p>\n";
    if (sensor_error.has_value()) {
        out += R"html(<p class="error" role="alert">Sensor scan failed: )html";
        append_text(out, espidfcpp::to_string(*sensor_error));
        out += "</p>\n";
    }
    out += R"html(<table>
<thead><tr><th>ROM ID</th><th>Name</th><th>Status</th><th>Temperature</th></tr></thead>
<tbody>
)html";
    for (const auto& mapping : data) {
        const OnewireDeviceIdText device_id =
            espidfcpp::format_device_id(mapping.device_id_);
        const SensorName name = effective_sensor_name(mapping);
        const SensorDetection detection =
            sensor_detection(mapping.device_id_, readings);
        out += R"html(<tr><td><code>)html";
        append_escaped(out, view(device_id));
        out += R"html(</code></td><td><input id=")html";
        append_text(out, kSensorNameFieldPrefix);
        append_escaped(out, view(device_id));
        out += R"html(" name=")html";
        append_text(out, kSensorNameFieldPrefix);
        append_escaped(out, view(device_id));
        out += R"html(" type="text" maxlength="32" value=")html";
        append_escaped(out, view(name));
        out += R"html("></td><td>)html";
        const auto* reading = find_reading(mapping.device_id_, readings);
        if (detection == SensorDetection::kNotDetected) {
            append_text(out, "✗ Not detected");
        } else if (reading != nullptr && !reading->temperature_.has_value()) {
            append_text(out, unreadable_text(reading->temperature_.error()));
        } else {
            append_text(out, "✓ Detected");
        }
        out += "</td><td>";
        if (reading != nullptr && reading->temperature_.has_value()) {
            const TempText text =
                format_temp_c_x100(reading->temperature_.value().raw());
            append_text(out, view(text));
            out += " °C";
        } else {
            out += "—";
        }
        out += "</td></tr>\n";
    }
    for (std::size_t slot = 0; slot < empty_sensor_slots(data); ++slot) {
        out +=
            "<tr><td>—</td><td>(no sensor)</td><td>○ No sensor</td>"
            "<td>—</td></tr>\n";
    }
    out += R"html(</tbody>
</table>
)html";
    append_field_error(out, errors, ConfigurationField::kSensorNames);
    out += "</fieldset>\n";
}

// The page script. Served separately so the form stays small and the browser
// can cache it; kept here rather than in a generated file so the host tests
// exercise exactly the bytes the firmware serves.
constexpr std::string_view kScript = R"js((function () {
  'use strict';
  var form = document.getElementById('config');
  if (!form) { return; }

  var testButton = document.getElementById('test-connectivity');
  var updateButton = document.getElementById('update-firmware');
  var updateStatus = document.getElementById('update-status');
  var versionElement = document.getElementById('firmware-version');
  var testBusy = false;
  var updateBusy = false;

  function bindReveal(button) {
    var input = document.getElementById(button.getAttribute('data-target'));
    if (!input) { return; }
    button.addEventListener('click', function () {
      var shown = input.type === 'text';
      input.type = shown ? 'password' : 'text';
      button.textContent = shown ? 'Show' : 'Hide';
      button.setAttribute('aria-pressed', shown ? 'false' : 'true');
    });
  }
  var revealButtons = document.querySelectorAll('button.reveal');
  for (var r = 0; r < revealButtons.length; ++r) {
    bindReveal(revealButtons[r]);
  }

  function stateText(state) {
    if (state === 'success') { return 'success'; }
    if (state === 'failure') { return 'failure'; }
    if (state === 'running') { return 'running'; }
    return 'not tested';
  }

  function setRow(id, text) {
    var element = document.getElementById(id);
    if (element) { element.textContent = text; }
  }

  function setStatus(text) {
    if (updateStatus) { updateStatus.textContent = text; }
  }

  function apFieldsChanged() {
    var apSsid = form.elements.namedItem('ap_ssid');
    var apPassword = form.elements.namedItem('ap_password');
    return (apSsid && apSsid.value !== apSsid.defaultValue) ||
           (apPassword && apPassword.value !== apPassword.defaultValue);
  }

  // The AP carries this page: testing from changed AP settings would cut the
  // browser off, so require a save and reboot first.
  function refreshButtons() {
    var changed = apFieldsChanged();
    if (testButton) {
      testButton.disabled = changed || testBusy || updateBusy;
      testButton.title = changed ? 'AP change must be saved first' : '';
    }
    if (updateButton) {
      updateButton.disabled = changed || testBusy || updateBusy;
      updateButton.title = changed ? 'AP change must be saved first' : '';
    }
  }

  var apSsid = form.elements.namedItem('ap_ssid');
  var apPassword = form.elements.namedItem('ap_password');
  if (apSsid) { apSsid.addEventListener('input', refreshButtons); }
  if (apPassword) {
    apPassword.addEventListener('input', refreshButtons);
  }
  refreshButtons();

  // The destination is the Apps Script /exec URL. Anything from '?' onward is
  // query/fragment junk a browser address bar adds; drop it before the value
  // is tested or saved.
  function trimDestination() {
    var input = form.elements.namedItem('dest_url');
    if (!input) { return; }
    var cut = input.value.indexOf('?');
    if (cut !== -1) { input.value = input.value.slice(0, cut); }
  }

  function buildTestParams() {
    trimDestination();
    var params = new URLSearchParams();
    params.set('sta_ssid', form.elements.namedItem('sta_ssid').value);
    params.set('sta_password',
               form.elements.namedItem('sta_password').value);
    params.set('ntp_host', form.elements.namedItem('ntp_host').value);
    params.set('dest_url', form.elements.namedItem('dest_url').value);
    return params;
  }

  // POST /test, then report 'busy', 'invalid', 'network', or null for started.
  function startTest(after) {
    var params = buildTestParams();
    fetch('/test', {
      method: 'POST',
      headers: {'Content-Type': 'application/x-www-form-urlencoded'},
      body: params.toString()
    }).then(function (response) {
      if (response.status === 409) {
        after('busy');
      } else if (response.status !== 202) {
        after('invalid');
      } else {
        after(null);
      }
    }).catch(function () {
      after('network');
    });
  }

  // Poll GET /test until the run finishes, then call onDone with the snapshot.
  function pollTest(onData, onDone) {
    fetch('/test').then(function (response) {
      return response.json();
    }).then(function (data) {
      onData(data);
      if (data.running) {
        setTimeout(function () { pollTest(onData, onDone); }, 1000);
      } else {
        onDone(data);
      }
    }).catch(function () {
      onDone(null);
    });
  }

  function renderTest(data) {
    var station = data.station || {};
    var stationText = stateText(station.state);
    if (station.state === 'success') {
      stationText += ' - ' + station.ip + ' (' + station.rssi + ' dBm)';
    } else if (station.state === 'failure') {
      var detail = station.reason_text || 'WiFi error';
      stationText += ' (' + detail + ', code ' + station.reason + ')';
    }
    setRow('test-station', stationText);

    var ntp = data.ntp || {};
    var ntpText = stateText(ntp.state);
    if (ntp.state === 'success') { ntpText += ' - epoch ' + ntp.epoch; }
    setRow('test-ntp', ntpText);

    var destination = data.destination || {};
    var destinationText = stateText(destination.state);
    if (destination.state === 'success') {
      destinationText = 'success - HTTP ' + destination.http_status;
    } else if (destination.state === 'failure') {
      if (destination.failure === 'not_configured') {
        destinationText = 'not configured';
      } else if (destination.failure === 'connectivity') {
        destinationText = 'connectivity failure';
      } else if (destination.failure === 'api') {
        destinationText = 'API failure';
        if (destination.http_status) {
          destinationText += ' (HTTP ' + destination.http_status + ')';
        }
      }
    }
    setRow('test-destination', destinationText);
  }

  if (testButton) {
    testButton.addEventListener('click', function () {
      setRow('test-station', 'running');
      setRow('test-ntp', 'not tested');
      setRow('test-destination', 'not tested');
      testBusy = true;
      refreshButtons();

      startTest(function (error) {
        if (error === 'busy') {
          alert('A connectivity test is already running.');
          testBusy = false;
          refreshButtons();
          return;
        }
        if (error) {
          alert(error === 'invalid'
                    ? 'The connectivity test settings are invalid.'
                    : 'The connectivity test could not start.');
          testBusy = false;
          refreshButtons();
          return;
        }
        pollTest(renderTest, function () {
          testBusy = false;
          refreshButtons();
        });
      });
    });
  }

  function finishUpdate() {
    updateBusy = false;
    refreshButtons();
  }

  function pollUpdate() {
    fetch('/update').then(function (response) {
      return response.json();
    }).then(function (data) {
      if (data.state === 'success') {
        setStatus('Update applied. The device is rebooting.');
        return;
      }
      if (data.state === 'failure') {
        setStatus('Update failed. The current firmware is still running.');
        finishUpdate();
        return;
      }
      setStatus('Applying update...');
      setTimeout(pollUpdate, 500);
    }).catch(function () {
      setStatus('The device is rebooting. Refresh after it restarts.');
      finishUpdate();
    });
  }

  function applyUpdate(latest) {
    setStatus('Applying update...');
    var params = new URLSearchParams();
    params.set('latest', latest);
    fetch('/update', {
      method: 'POST',
      headers: {'Content-Type': 'application/x-www-form-urlencoded'},
      body: params.toString()
    }).then(function (response) {
      if (response.status === 409) {
        setStatus('An update is already running.');
        finishUpdate();
        return;
      }
      if (response.status !== 202) {
        setStatus('No update is available.');
        finishUpdate();
        return;
      }
      pollUpdate();
    }).catch(function () {
      setStatus('The update could not be started.');
      finishUpdate();
    });
  }

  if (updateButton) {
    updateButton.addEventListener('click', function () {
      updateBusy = true;
      refreshButtons();
      setStatus('Checking for updates...');

      startTest(function (error) {
        if (error === 'busy') {
          setStatus('A connectivity test is already running.');
          finishUpdate();
          return;
        }
        if (error) {
          setStatus('The update check could not start.');
          finishUpdate();
          return;
        }
        pollTest(renderTest, function (data) {
          if (!data) {
            setStatus('The update check could not finish.');
            finishUpdate();
            return;
          }
          if (!data.available || !data.latest) {
            setStatus(data.latest
                          ? 'No newer firmware. Latest release: ' +
                                data.latest + '.'
                          : 'No newer firmware is available.');
            finishUpdate();
            return;
          }
          var current = versionElement ? versionElement.textContent
                                       : 'current';
          var message = 'Current firmware: ' + current +
                        '\nLatest release: ' + data.latest +
                        '\n\nUpdate now? The device will reboot.';
          if (!confirm(message)) {
            setStatus('Update cancelled.');
            finishUpdate();
            return;
          }
          applyUpdate(data.latest);
        });
      });
    });
  }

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

    // Trim before the changed-field comparison, so a pasted URL with junk is
    // saved in its clean form and still counts as a change.
    trimDestination();

    // Post only the fields the user changed: the server treats an absent field
    // as "keep the current value".
    var changedForm = document.createElement('form');
    changedForm.method = 'post';
    changedForm.action = '/config';
    var changed = 0;
    for (var i = 0; i < form.elements.length; ++i) {
      var field = form.elements[i];
      if (!field.name) { continue; }
      var isCheckbox = field.type === 'checkbox';
      var isSelect = field.tagName === 'SELECT';
      var initial = isCheckbox ? field.defaultChecked : field.defaultValue;
      if (isSelect) {
        var defaultOption = field.querySelector('option[selected]');
        initial = defaultOption ? defaultOption.value
                                : field.options[0].value;
      }
      var current = isCheckbox ? field.checked : field.value;
      if (current === initial) { continue; }
      var hidden = document.createElement('input');
      hidden.type = 'hidden';
      hidden.name = field.name;
      hidden.value = isCheckbox ? (field.checked ? 'true' : 'false')
                                : field.value;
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
)js";

// FNV-1a over the script bytes. Any edit changes the version query, so a
// browser that cached the old URL fetches the new asset immediately.
constexpr std::uint32_t fnv1a_32(std::string_view text) noexcept
{
    std::uint32_t hash = 2166136261U;
    for (const char c : text) {
        hash ^= static_cast<std::uint8_t>(c);
        hash *= 16777619U;
    }
    return hash;
}

// The script is sent as one response body; a larger asset would overflow the
// handler's fixed-capacity response buffer or be truncated before the browser
// can parse it.
static_assert(kScript.size() <= kPageCapacity,
              "config script must fit the HTTP response buffer");

constexpr std::uint32_t kScriptVersion = fnv1a_32(kScript);

constexpr void append_script_url(Page& out) noexcept
{
    out += "/config.js?v=";
    utility::append_hex(out, kScriptVersion);
}

constexpr void append_document_end(Page& out) noexcept
{
    out += R"html(<button type="submit">Save</button>
</form>
<script src=")html";
    append_script_url(out);
    out += R"html("></script>
</main>
</body>
</html>
)html";
}

}  // namespace

std::string_view script() noexcept
{
    return kScript;
}

void render_form(ConfigurationData const& data,
                 ConfigurationErrors const& errors,
                 espidfcpp::Ds18b20Readings const& readings,
                 std::uint32_t render_sequence, Page& out,
                 std::optional<espidfcpp::Ds18b20Error> sensor_error) noexcept
{
    append_document_start(out);
    append_access_point_section(out, data, errors);
    append_station_section(out, data, errors);
    append_connectivity_section(out, data, errors);
    append_polling_section(out, data, errors);
    append_updates_section(out);
    append_sensor_name_mappings_section(out, data.sensor_name_mappings_, errors,
                                        readings, render_sequence,
                                        sensor_error);
    append_document_end(out);
}

void render_saved(std::uint32_t render_sequence, Page& out) noexcept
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
<p>Render #)html";
    utility::append_uint(out, render_sequence);
    out += R"html(</p>
<p>The new settings were written to NVS. The device is rebooting now.</p>
<p><a class="button" href="/">Refresh</a></p>
</main>
</body>
</html>
)html";
}

}  // namespace thermo::logic::configuration_page
