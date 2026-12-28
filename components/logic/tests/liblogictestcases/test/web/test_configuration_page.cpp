// Tests for the configuration page renderer (§5.1.1, §6).
//
// The renderer is pure, so the cases assert on the exact HTML the firmware
// serves: prefilled values, the request limits, field errors, escaping of
// untrusted values, and the success page's return to the form.
#include "logic/web/configuration_page.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <expected>
#include <string>
#include <string_view>

#include <cstddef>
#include <cstdint>

#include "espidfcpp/ds18b20.hpp"
#include "espidfcpp/wifi_types.hpp"
#include "logic/configuration_data.hpp"
#include "logic/configuration_validation.hpp"
#include "logic/firmware_version.hpp"
#include "unity.h"

namespace {

using thermo::espidfcpp::Ds18b20Error;
using thermo::espidfcpp::Ds18b20Readings;
using thermo::espidfcpp::SsidVisibility;
using thermo::espidfcpp::TemperatureReadError;
using thermo::espidfcpp::TemperatureSensorReading;
using thermo::logic::ConfigurationData;
using thermo::logic::ConfigurationError;
using thermo::logic::ConfigurationErrors;
using thermo::logic::ConfigurationField;
using thermo::logic::parse_device_id;
using thermo::logic::SensorNameMapping;
using thermo::logic::configuration_page::Page;
using thermo::logic::configuration_page::render_form;
using thermo::logic::configuration_page::render_saved;
using thermo::logic::configuration_page::script;
using thermo::utility::CentiCelsius;

std::string_view view(Page const& page)
{
    return std::string_view(page.c_str(), page.size());
}

bool contains(Page const& page, std::string_view needle)
{
    return view(page).find(needle) != std::string_view::npos;
}

ConfigurationData make_data()
{
    ConfigurationData data;
    data.wifi_.access_point_.ssid = "Thermo";
    data.wifi_.access_point_.password = "thermo12";
    data.wifi_.access_point_.channel = 6;
    data.wifi_.access_point_.visibility = SsidVisibility::hidden;
    data.wifi_.station_.ssid = "OfficeWiFi";
    data.wifi_.station_.password = "station12";
    return data;
}

void add_mapping(ConfigurationData& data, std::string_view id_hex,
                 std::string_view name)
{
    const auto device_id = parse_device_id(id_hex);
    TEST_ASSERT_TRUE(device_id.has_value());
    SensorNameMapping mapping;
    mapping.device_id_ = *device_id;
    mapping.sensor_name_.append(name.data(), name.size());
    data.sensor_name_mappings_.push_back(mapping);
}

enum class Readable : std::uint8_t { kUnreadable = 0, kReadable };

// A scan result for one device. Unreadable leaves the temperature
// empty: discovered, but unreadable.
void add_reading(Ds18b20Readings& readings, std::string_view id_hex,
                 Readable readable)
{
    const auto device_id = parse_device_id(id_hex);
    TEST_ASSERT_TRUE(device_id.has_value());
    TemperatureSensorReading reading{};
    reading.device_id_ = *device_id;
    if (readable == Readable::kReadable) {
        reading.temperature_ = CentiCelsius{2150};
    }
    readings.push_back(reading);
}

// A scan result for one device that was discovered but could not
// be read for the given reason.
void add_unreadable_reading(Ds18b20Readings& readings, std::string_view id_hex,
                            TemperatureReadError error)
{
    const auto device_id = parse_device_id(id_hex);
    TEST_ASSERT_TRUE(device_id.has_value());
    TemperatureSensorReading reading{};
    reading.device_id_ = *device_id;
    reading.temperature_ = std::unexpected(error);
    readings.push_back(reading);
}

std::size_t count_occurrences(Page const& page, std::string_view needle)
{
    std::size_t count = 0;
    std::string_view rest = view(page);
    for (;;) {
        const std::size_t pos = rest.find(needle);
        if (pos == std::string_view::npos) {
            break;
        }
        ++count;
        rest = rest.substr(pos + needle.size());
    }
    return count;
}

void assert_sensor_error_page(Ds18b20Error error, std::string_view description)
{
    auto data = make_data();
    add_mapping(data, "28FF64A1B21603C4", "Garage");
    Page page;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, page,
                error);

    const std::string_view html = view(page);
    const auto legend_pos = html.find("<legend>Temperature sensors</legend>");
    const auto alert_pos = html.find(R"(class="error" role="alert")");
    const auto table_pos = html.find("<table>", legend_pos);
    TEST_ASSERT_TRUE(legend_pos != std::string_view::npos);
    TEST_ASSERT_TRUE(alert_pos != std::string_view::npos);
    TEST_ASSERT_TRUE(table_pos != std::string_view::npos);
    TEST_ASSERT_TRUE(legend_pos < alert_pos);
    TEST_ASSERT_TRUE(alert_pos < table_pos);
    TEST_ASSERT_TRUE(contains(page, "Sensor scan failed: "));
    TEST_ASSERT_TRUE(contains(page, description));
    TEST_ASSERT_TRUE(contains(page, "<td>✗ Not detected</td><td>—</td>"));
    TEST_ASSERT_TRUE(contains(page, R"(name="sensor_name_28FF64A1B21603C4")"));
}

}  // namespace

// --- The form ----------------------------------------------------------------

TEST_CASE("configuration page: the form posts to /config",
          "[configuration_page]")
{
    Page page;
    render_form(make_data(), ConfigurationErrors{}, Ds18b20Readings{}, 1U,
                page);
    TEST_ASSERT_TRUE(contains(page, R"(action="/config")"));
    TEST_ASSERT_TRUE(contains(page, R"(method="post")"));
}

TEST_CASE("configuration page: current values are prefilled",
          "[configuration_page]")
{
    Page page;
    render_form(make_data(), ConfigurationErrors{}, Ds18b20Readings{}, 1U,
                page);

    TEST_ASSERT_TRUE(contains(page, R"(name="ap_ssid")"));
    TEST_ASSERT_TRUE(contains(page, R"(value="Thermo")"));
    TEST_ASSERT_TRUE(contains(page, R"(name="ap_password")"));
    TEST_ASSERT_TRUE(contains(page, R"(value="thermo12")"));
    TEST_ASSERT_TRUE(contains(page, R"(name="ap_channel")"));
    TEST_ASSERT_TRUE(contains(page, R"(value="6")"));
    TEST_ASSERT_TRUE(contains(page, R"(name="sta_ssid")"));
    TEST_ASSERT_TRUE(contains(page, R"(value="OfficeWiFi")"));
    TEST_ASSERT_TRUE(contains(page, R"(name="sta_password")"));
    TEST_ASSERT_TRUE(contains(page, R"(value="station12")"));
    TEST_ASSERT_TRUE(contains(page, R"(name="ntp_host")"));
    TEST_ASSERT_TRUE(contains(page, R"(value="time.nrc.ca")"));
    TEST_ASSERT_TRUE(contains(page, R"(name="dest_url")"));
    // Build the expected value in steps: GCC's analyzer reports a false
    // positive for `std::string + char` here, so avoid `operator+`.
    std::string expected_destination = R"(value=")";
    expected_destination += thermo::logic::kDefaultDestination;
    expected_destination += '"';
    TEST_ASSERT_TRUE(contains(page, expected_destination));
    // The test button and its result rows follow the destination field.
    TEST_ASSERT_TRUE(contains(page, R"(id="test-connectivity")"));
    TEST_ASSERT_TRUE(contains(page, R"(id="test-station")"));
    TEST_ASSERT_TRUE(contains(page, R"(id="test-ntp")"));
    TEST_ASSERT_TRUE(contains(page, R"(id="test-destination")"));
    TEST_ASSERT_TRUE(contains(page, "Test connectivity"));
    const auto dest_pos = view(page).find(R"(name="dest_url")");
    const auto button_pos = view(page).find(R"(id="test-connectivity")");
    TEST_ASSERT_TRUE(dest_pos != std::string_view::npos);
    TEST_ASSERT_TRUE(button_pos != std::string_view::npos);
    TEST_ASSERT_TRUE(dest_pos < button_pos);
}

TEST_CASE("configuration page: the test button talks to /test",
          "[configuration_page]")
{
    const std::string_view js = script();
    TEST_ASSERT_TRUE(js.find("test-connectivity") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("'/test'") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("URLSearchParams") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("AP change must be saved first") !=
                     std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("data.running") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("test-station") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("reason_text") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("test-ntp") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("test-destination") != std::string_view::npos);
}

TEST_CASE("configuration page: the browser trims the destination",
          "[configuration_page]")
{
    const std::string_view js = script();
    const auto definition = js.find("function trimDestination()");
    TEST_ASSERT_TRUE(definition != std::string_view::npos);
    // Drops everything from the first '?' onward.
    TEST_ASSERT_TRUE(js.find("indexOf('?')") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find(".slice(0, cut)") != std::string_view::npos);

    // Called before the Test request is built and again before the Save
    // changed-field comparison, so both paths use the trimmed value.
    const auto first_call = js.find("trimDestination();");
    const auto test_destination = js.find("params.set('dest_url'");
    const auto save_form = js.find("var changedForm");
    TEST_ASSERT_TRUE(first_call != std::string_view::npos);
    TEST_ASSERT_TRUE(test_destination != std::string_view::npos);
    TEST_ASSERT_TRUE(save_form != std::string_view::npos);
    TEST_ASSERT_TRUE(first_call < test_destination);
    TEST_ASSERT_TRUE(js.rfind("trimDestination();") < save_form);
    TEST_ASSERT_TRUE(js.rfind("trimDestination();") > test_destination);
}

TEST_CASE("configuration page: the destination row explains each outcome",
          "[configuration_page]")
{
    const std::string_view js = script();
    // The destination stage names why it failed, because HTTP 200 alone does
    // not distinguish a healthy receiver from an Apps Script error page.
    TEST_ASSERT_TRUE(js.find("destination.failure") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("'not configured'") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("'connectivity failure'") !=
                     std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("'API failure'") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("'success - HTTP '") != std::string_view::npos);
}

TEST_CASE("configuration page: polling interval is a closed choice box",
          "[configuration_page]")
{
    Page page;
    render_form(make_data(), ConfigurationErrors{}, Ds18b20Readings{}, 1U,
                page);

    const std::string_view html = view(page);
    const auto connectivity_pos = html.find("<legend>Connectivity</legend>");
    const auto polling_pos = html.find("<legend>Polling</legend>");
    const auto sensors_pos = html.find("<legend>Temperature sensors</legend>");
    TEST_ASSERT_TRUE(connectivity_pos != std::string_view::npos);
    TEST_ASSERT_TRUE(polling_pos != std::string_view::npos);
    TEST_ASSERT_TRUE(sensors_pos != std::string_view::npos);
    TEST_ASSERT_TRUE(connectivity_pos < polling_pos);
    TEST_ASSERT_TRUE(polling_pos < sensors_pos);

    TEST_ASSERT_TRUE(
        contains(page, R"(<select id="interval_s" name="interval_s">)"));
    TEST_ASSERT_FALSE(contains(page, R"(<input id="interval_s")"));
    for (const auto& choice : thermo::logic::kPollIntervalChoices) {
        std::string option = R"(<option value=")";
        option += std::to_string(choice.seconds);
        option += '"';
        if (choice.seconds == thermo::logic::kDefaultPollIntervalSeconds) {
            option += " selected";
        }
        option += '>';
        option += choice.label;
        option += "</option>";
        TEST_ASSERT_TRUE(contains(page, option));
    }
}

TEST_CASE("configuration page: polling interval selects the configured choice",
          "[configuration_page]")
{
    auto data = make_data();
    data.connectivity_.poll_interval_seconds = 14400;
    Page page;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, page);
    TEST_ASSERT_TRUE(
        contains(page, R"(<option value="14400" selected>4 hours</option>)"));
    TEST_ASSERT_FALSE(contains(page, R"(<option value="3600" selected>)"));
}

TEST_CASE(
    "configuration page: an unmatched polling interval defaults to one "
    "hour",
    "[configuration_page]")
{
    auto data = make_data();
    data.connectivity_.poll_interval_seconds = 123;
    Page page;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, page);
    TEST_ASSERT_TRUE(
        contains(page, R"(<option value="3600" selected>1 hour</option>)"));
    TEST_ASSERT_FALSE(contains(page, R"(<option value="123")"));
}

TEST_CASE("configuration page: a polling interval error is rendered inline",
          "[configuration_page]")
{
    ConfigurationErrors errors;
    errors.push_back(ConfigurationError{ConfigurationField::kPollInterval,
                                        thermo::logic::kPollIntervalMessage});
    Page page;
    render_form(make_data(), errors, Ds18b20Readings{}, 1U, page);
    TEST_ASSERT_TRUE(contains(page, R"(class="error" role="alert")"));
    TEST_ASSERT_TRUE(contains(page, thermo::logic::kPollIntervalMessage));
}

TEST_CASE("configuration page: the script posts select changes",
          "[configuration_page]")
{
    const std::string_view js = script();
    TEST_ASSERT_TRUE(js.find("field.tagName === 'SELECT'") !=
                     std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("option[selected]") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("field.options[0].value") !=
                     std::string_view::npos);
}

TEST_CASE("configuration page: addressing toggles and fields are rendered",
          "[configuration_page]")
{
    auto data = make_data();
    data.addressing_.static_ip_enabled_ = true;
    data.addressing_.dhcp_enabled_ = false;
    data.addressing_.static_ip_ = "192.168.1.50";
    data.addressing_.static_gateway_ = "192.168.1.1";
    data.addressing_.static_netmask_ = "255.255.255.0";
    data.addressing_.static_dns_ = "8.8.8.8";
    Page page;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, page);

    TEST_ASSERT_TRUE(contains(page, R"(name="static_enabled")"));
    TEST_ASSERT_TRUE(contains(page, R"(type="checkbox" value="true" checked)"));
    TEST_ASSERT_TRUE(contains(page, R"(name="dhcp_enabled")"));
    TEST_ASSERT_TRUE(contains(page, R"(name="static_ip")"));
    TEST_ASSERT_TRUE(contains(page, R"(value="192.168.1.50")"));
    TEST_ASSERT_TRUE(contains(page, R"(name="static_gateway")"));
    TEST_ASSERT_TRUE(contains(page, R"(value="192.168.1.1")"));
    TEST_ASSERT_TRUE(contains(page, R"(name="static_netmask")"));
    TEST_ASSERT_TRUE(contains(page, R"(value="255.255.255.0")"));
    TEST_ASSERT_TRUE(contains(page, R"(name="static_dns")"));
    TEST_ASSERT_TRUE(contains(page, R"(value="8.8.8.8")"));
    // The help text names the DHCP-pool requirement and the fallback effect.
    TEST_ASSERT_TRUE(contains(page, "reserved"));
    TEST_ASSERT_TRUE(contains(page, "excluded from the router's DHCP pool"));
    TEST_ASSERT_TRUE(contains(page, "source IP"));

    // Defaults: static unchecked, DHCP checked.
    Page defaults;
    render_form(make_data(), ConfigurationErrors{}, Ds18b20Readings{}, 1U,
                defaults);
    const auto dhcp_pos = view(defaults).find(R"(name="dhcp_enabled")");
    TEST_ASSERT_TRUE(dhcp_pos != std::string_view::npos);
    TEST_ASSERT_TRUE(view(defaults).find(" checked", dhcp_pos) <
                     view(defaults).find('>', dhcp_pos));
}

TEST_CASE("configuration page: addressing values are HTML-escaped",
          "[configuration_page]")
{
    auto data = make_data();
    data.addressing_.static_ip_ = R"(a"b<c>&d'e)";
    Page page;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, page);
    TEST_ASSERT_TRUE(contains(page, "a&quot;b&lt;c&gt;&amp;d&#39;e"));
    TEST_ASSERT_FALSE(contains(page, R"(a"b<c>&d'e)"));
}

TEST_CASE("configuration page: the automatic-update checkbox reflects the flag",
          "[configuration_page]")
{
    auto data = make_data();
    Page unchecked;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, unchecked);
    TEST_ASSERT_TRUE(contains(unchecked, R"(name="auto_update")"));
    TEST_ASSERT_TRUE(contains(unchecked, "Update firmware automatically"));
    const auto unchecked_pos = view(unchecked).find(R"(name="auto_update")");
    const auto unchecked_end = view(unchecked).find('>', unchecked_pos);
    TEST_ASSERT_TRUE(unchecked_pos != std::string_view::npos);
    TEST_ASSERT_TRUE(unchecked_end != std::string_view::npos);
    TEST_ASSERT_TRUE(view(unchecked)
                         .substr(unchecked_pos, unchecked_end - unchecked_pos)
                         .find(" checked") == std::string_view::npos);

    data.auto_update_ = true;
    Page checked;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, checked);
    const auto checked_pos = view(checked).find(R"(name="auto_update")");
    const auto checked_end = view(checked).find('>', checked_pos);
    TEST_ASSERT_TRUE(checked_pos != std::string_view::npos);
    TEST_ASSERT_TRUE(checked_end != std::string_view::npos);
    TEST_ASSERT_TRUE(view(checked)
                         .substr(checked_pos, checked_end - checked_pos)
                         .find(" checked") != std::string_view::npos);
}

TEST_CASE("configuration page: an automatic-update error is rendered inline",
          "[configuration_page]")
{
    ConfigurationErrors errors;
    errors.push_back(ConfigurationError{ConfigurationField::kAutoUpdate,
                                        thermo::logic::kBooleanMessage});
    Page page;
    render_form(make_data(), errors, Ds18b20Readings{}, 1U, page);
    TEST_ASSERT_TRUE(contains(page, R"(class="error" role="alert")"));
    TEST_ASSERT_TRUE(contains(page, thermo::logic::kBooleanMessage));
}

TEST_CASE("configuration page: the script posts checkbox state",
          "[configuration_page]")
{
    const std::string_view js = script();
    TEST_ASSERT_TRUE(js.find("field.type === 'checkbox'") !=
                     std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("field.defaultChecked") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("field.checked") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("'true' : 'false'") != std::string_view::npos);
}

TEST_CASE("configuration page: the firmware section shows the running version",
          "[configuration_page]")
{
    Page page;
    render_form(make_data(), ConfigurationErrors{}, Ds18b20Readings{}, 1U,
                page);

    TEST_ASSERT_TRUE(contains(page, "<legend>Firmware</legend>"));
    TEST_ASSERT_TRUE(contains(page, R"(id="firmware-version")"));
    TEST_ASSERT_TRUE(contains(page, thermo::logic::kFirmwareVersion));
    TEST_ASSERT_TRUE(contains(page, R"(id="update-firmware")"));
    TEST_ASSERT_TRUE(contains(page, "Update firmware"));
    TEST_ASSERT_TRUE(contains(page, R"(id="update-status")"));
    // The status line is a live region so a screen reader announces changes.
    TEST_ASSERT_TRUE(contains(page, R"(role="status" aria-live="polite")"));

    // The firmware controls follow the polling settings and precede the
    // sensor table.
    const std::string_view html = view(page);
    const auto polling_pos = html.find("<legend>Polling</legend>");
    const auto firmware_pos = html.find("<legend>Firmware</legend>");
    const auto sensors_pos = html.find("<legend>Temperature sensors</legend>");
    TEST_ASSERT_TRUE(polling_pos != std::string_view::npos);
    TEST_ASSERT_TRUE(firmware_pos != std::string_view::npos);
    TEST_ASSERT_TRUE(sensors_pos != std::string_view::npos);
    TEST_ASSERT_TRUE(polling_pos < firmware_pos);
    TEST_ASSERT_TRUE(firmware_pos < sensors_pos);
}

TEST_CASE("configuration page: the update button checks and applies a release",
          "[configuration_page]")
{
    const std::string_view js = script();
    TEST_ASSERT_TRUE(js.find("update-firmware") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("update-status") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("firmware-version") != std::string_view::npos);

    // The check reuses the connectivity test's /test request and poll path.
    TEST_ASSERT_TRUE(js.find("startTest(") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("pollTest(renderTest") != std::string_view::npos);

    // A newer release is confirmed with the current and latest tags before
    // the browser posts the checked tag to /update.
    TEST_ASSERT_TRUE(js.find("confirm(message)") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("data.available") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("data.latest") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("params.set('latest'") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("fetch('/update'") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("response.status !== 202") !=
                     std::string_view::npos);

    // No download progress: the page only reports the coarse states.
    TEST_ASSERT_FALSE(js.find("download") != std::string_view::npos);
    TEST_ASSERT_FALSE(js.find("percent") != std::string_view::npos);
}

TEST_CASE("configuration page: the update button shares the test guards",
          "[configuration_page]")
{
    const std::string_view js = script();
    // Both buttons are refreshed from the same helper, which disables them
    // while an AP change is unsaved or the other action is running.
    TEST_ASSERT_TRUE(js.find("function refreshButtons()") !=
                     std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("updateButton.disabled") !=
                     std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("testButton.disabled") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("updateBusy") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("testBusy") != std::string_view::npos);
}

TEST_CASE("configuration page: the channel limits are rendered",
          "[configuration_page]")
{
    Page page;
    render_form(make_data(), ConfigurationErrors{}, Ds18b20Readings{}, 1U,
                page);
    TEST_ASSERT_TRUE(contains(page, R"(min="1" max="13")"));
    TEST_ASSERT_TRUE(contains(page, R"(maxlength="32")"));
    TEST_ASSERT_TRUE(contains(page, R"(minlength="8" maxlength="63")"));
    TEST_ASSERT_TRUE(contains(page, R"(maxlength="64")"));
    TEST_ASSERT_TRUE(contains(page, R"(maxlength="1024")"));
}

TEST_CASE("configuration page: a maximum-length destination fits the page",
          "[configuration_page]")
{
    auto data = make_data();
    data.connectivity_.destination.clear();
    for (std::size_t i = 0; i < data.connectivity_.destination.capacity();
         ++i) {
        data.connectivity_.destination.push_back(i == 0 ? 'h' : 'd');
    }
    Page page;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, page);
    TEST_ASSERT_TRUE(contains(page, R"(name="dest_url")"));
    TEST_ASSERT_TRUE(page.size() < page.capacity());
}

TEST_CASE("configuration page: a full form with a maximum destination fits",
          "[configuration_page]")
{
    auto data = make_data();
    data.connectivity_.destination.clear();
    for (std::size_t i = 0; i < data.connectivity_.destination.capacity();
         ++i) {
        data.connectivity_.destination.push_back(i == 0 ? 'h' : 'd');
    }
    add_mapping(data, "0102030405060708", std::string(32, 'A'));
    add_mapping(data, "1112131415161718", std::string(32, 'B'));
    add_mapping(data, "2122232425262728", std::string(32, 'C'));
    Page page;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, page);
    TEST_ASSERT_TRUE(contains(page, R"(</html>)"));
    TEST_ASSERT_TRUE(contains(page, R"(<script src="/config.js?v=)"));
    TEST_ASSERT_TRUE(page.size() < page.capacity());
}

TEST_CASE("configuration page: the script fits the response buffer",
          "[configuration_page]")
{
    const std::string_view js = script();
    TEST_ASSERT_TRUE(js.size() <=
                     thermo::logic::configuration_page::kPageCapacity);
    TEST_ASSERT_TRUE(js.find("addEventListener('click'") !=
                     std::string_view::npos);
}

TEST_CASE("configuration page: the client limit is fixed at one",
          "[configuration_page]")
{
    Page page;
    render_form(make_data(), ConfigurationErrors{}, Ds18b20Readings{}, 1U,
                page);
    TEST_ASSERT_FALSE(contains(page, R"(name="ap_max_connections")"));
    TEST_ASSERT_TRUE(contains(page, "Clients: one at a time"));
}

TEST_CASE("configuration page: the current visibility is selected",
          "[configuration_page]")
{
    Page hidden;
    render_form(make_data(), ConfigurationErrors{}, Ds18b20Readings{}, 1U,
                hidden);
    TEST_ASSERT_TRUE(contains(hidden, R"(<option value="hidden" selected>)"));

    auto visible_data = make_data();
    visible_data.wifi_.access_point_.visibility = SsidVisibility::visible;
    Page visible;
    render_form(visible_data, ConfigurationErrors{}, Ds18b20Readings{}, 1U,
                visible);
    TEST_ASSERT_TRUE(contains(visible, R"(<option value="visible" selected>)"));
}

TEST_CASE("configuration page: values are HTML-escaped", "[configuration_page]")
{
    auto data = make_data();
    data.wifi_.access_point_.ssid = R"(a"b<c>&d'e)";
    Page page;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, page);
    TEST_ASSERT_TRUE(contains(page, "a&quot;b&lt;c&gt;&amp;d&#39;e"));
    // The raw text must not appear.
    TEST_ASSERT_FALSE(contains(page, R"(a"b<c>&d'e)"));
}

TEST_CASE("configuration page: field errors are rendered inline",
          "[configuration_page]")
{
    ConfigurationErrors errors;
    errors.push_back(
        ConfigurationError{ConfigurationField::kAccessPointPassword,
                           "Password must be 8-63 characters"});
    Page page;
    render_form(make_data(), errors, Ds18b20Readings{}, 1U, page);
    TEST_ASSERT_TRUE(contains(page, R"(class="error" role="alert")"));
    TEST_ASSERT_TRUE(contains(page, "Password must be 8-63 characters"));
}

TEST_CASE("configuration page: the form links the cached script",
          "[configuration_page]")
{
    Page page;
    render_form(make_data(), ConfigurationErrors{}, Ds18b20Readings{}, 1U,
                page);
    TEST_ASSERT_TRUE(contains(page, R"(<script src="/config.js?v=)"));
    // The script moved out of the page; only the versioned link remains.
    TEST_ASSERT_FALSE(contains(page, "field.defaultValue"));
    TEST_ASSERT_FALSE(contains(page, "No changes to save."));
}

TEST_CASE("configuration page: each password has a reveal button",
          "[configuration_page]")
{
    Page page;
    render_form(make_data(), ConfigurationErrors{}, Ds18b20Readings{}, 1U,
                page);
    TEST_ASSERT_TRUE(contains(
        page, R"(type="button" class="reveal" data-target="ap_password")"));
    TEST_ASSERT_TRUE(contains(page, R"(data-target="sta_password")"));
    TEST_ASSERT_TRUE(contains(page, R"(aria-pressed="false")"));
    TEST_ASSERT_TRUE(contains(page, R"(>Show</button>)"));
}

TEST_CASE("configuration page: the script asset carries the page logic",
          "[configuration_page]")
{
    const std::string_view js = script();
    TEST_ASSERT_TRUE(js.find("field.defaultValue") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("No changes to save.") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("button.reveal") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("data-target") != std::string_view::npos);
    TEST_ASSERT_TRUE(js.find("aria-pressed") != std::string_view::npos);
}

// --- Sensor name table -------------------------------------------------------

TEST_CASE("configuration page: a sensor mapping renders its ROM ID and name",
          "[configuration_page]")
{
    auto data = make_data();
    add_mapping(data, "28FF64A1B21603C4", "Garage");
    Page page;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, page);

    TEST_ASSERT_TRUE(contains(page, "<th>ROM ID</th>"));
    TEST_ASSERT_TRUE(contains(page, "<th>Name</th>"));
    TEST_ASSERT_TRUE(contains(page, "<code>28FF64A1B21603C4</code>"));
    TEST_ASSERT_TRUE(contains(page, R"(id="sensor_name_28FF64A1B21603C4")"));
    TEST_ASSERT_TRUE(contains(page, R"(name="sensor_name_28FF64A1B21603C4")"));
    TEST_ASSERT_TRUE(contains(page, R"(maxlength="32")"));
    TEST_ASSERT_TRUE(contains(page, R"(value="Garage")"));
}

TEST_CASE("configuration page: an empty sensor name renders the ROM ID",
          "[configuration_page]")
{
    auto data = make_data();
    add_mapping(data, "28FF64A1B21603C4", "");
    Page page;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, page);
    TEST_ASSERT_TRUE(contains(page, R"(value="28FF64A1B21603C4")"));
}

TEST_CASE("configuration page: sensor names are HTML-escaped",
          "[configuration_page]")
{
    auto data = make_data();
    add_mapping(data, "28FF64A1B21603C4", R"(a"b<c>&d'e)");
    Page page;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, page);
    TEST_ASSERT_TRUE(contains(page, "a&quot;b&lt;c&gt;&amp;d&#39;e"));
    TEST_ASSERT_FALSE(contains(page, R"(a"b<c>&d'e)"));
}

TEST_CASE("configuration page: a readable sensor shows its temperature",
          "[configuration_page]")
{
    auto data = make_data();
    add_mapping(data, "28FF64A1B21603C4", "Garage");
    Ds18b20Readings readings;
    add_reading(readings, "28FF64A1B21603C4", Readable::kReadable);
    Page page;
    render_form(data, ConfigurationErrors{}, readings, 1U, page);

    TEST_ASSERT_TRUE(contains(page, "✓ Detected"));
    TEST_ASSERT_TRUE(contains(page, "21.5 °C"));
    TEST_ASSERT_FALSE(contains(page, "✗ Not detected"));
}

TEST_CASE("configuration page: an unreadable sensor is detected-unreadable",
          "[configuration_page]")
{
    auto data = make_data();
    add_mapping(data, "28FF64A1B21603C4", "Garage");
    Ds18b20Readings readings;
    add_reading(readings, "28FF64A1B21603C4", Readable::kUnreadable);
    Page page;
    render_form(data, ConfigurationErrors{}, readings, 1U, page);

    // The fixture's default-constructed reading carries the
    // presence-lost error the protocol seeds at discovery.
    TEST_ASSERT_TRUE(contains(page, "⚠ Detected — presence lost"));
    TEST_ASSERT_FALSE(contains(page, "21.5 °C"));
    TEST_ASSERT_TRUE(contains(page, "<td>—</td>"));
}

TEST_CASE("configuration page: a CRC failure is named on the page",
          "[configuration_page]")
{
    auto data = make_data();
    add_mapping(data, "28FF64A1B21603C4", "Garage");
    Ds18b20Readings readings;
    add_unreadable_reading(readings, "28FF64A1B21603C4",
                           TemperatureReadError::kScratchpadBadCrc);
    Page page;
    render_form(data, ConfigurationErrors{}, readings, 1U, page);

    TEST_ASSERT_TRUE(contains(page, "⚠ Detected — CRC mismatch"));
    TEST_ASSERT_FALSE(contains(page, "21.5 °C"));
}

TEST_CASE("configuration page: a silent scratchpad is named on the page",
          "[configuration_page]")
{
    auto data = make_data();
    add_mapping(data, "28FF64A1B21603C4", "Garage");
    Ds18b20Readings readings;
    add_unreadable_reading(readings, "28FF64A1B21603C4",
                           TemperatureReadError::kScratchpadNoResponse);
    Page page;
    render_form(data, ConfigurationErrors{}, readings, 1U, page);

    TEST_ASSERT_TRUE(contains(page, "⚠ Detected — no response"));
    TEST_ASSERT_FALSE(contains(page, "21.5 °C"));
}

TEST_CASE("configuration page: the form shows its render number",
          "[configuration_page]")
{
    Page page;
    render_form(make_data(), ConfigurationErrors{}, Ds18b20Readings{}, 42U,
                page);

    TEST_ASSERT_TRUE(contains(page, "<p>Render #42</p>"));
}

TEST_CASE("configuration page: an absent sensor is not detected but editable",
          "[configuration_page]")
{
    auto data = make_data();
    add_mapping(data, "28FF64A1B21603C4", "Garage");
    Page page;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, page);

    TEST_ASSERT_TRUE(contains(page, "✗ Not detected"));
    TEST_ASSERT_TRUE(contains(page, R"(name="sensor_name_28FF64A1B21603C4")"));
    TEST_ASSERT_TRUE(contains(page, R"(value="Garage")"));
    TEST_ASSERT_TRUE(contains(page, "<td>—</td>"));
}

TEST_CASE("configuration page: unused slots render as placeholder rows",
          "[configuration_page]")
{
    auto data = make_data();
    add_mapping(data, "28FF64A1B21603C4", "Garage");
    Page page;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, page);

    TEST_ASSERT_TRUE(contains(page, "<legend>Temperature sensors</legend>"));
    TEST_ASSERT_TRUE(contains(page, "<th>Status</th><th>Temperature</th>"));
    TEST_ASSERT_EQUAL_UINT(2, count_occurrences(page, "○ No sensor"));
    TEST_ASSERT_EQUAL_UINT(2, count_occurrences(page, "(no sensor)"));
    TEST_ASSERT_FALSE(contains(page, "No sensors have been discovered yet."));
}

TEST_CASE("configuration page: no mappings renders only placeholder rows",
          "[configuration_page]")
{
    Page page;
    render_form(make_data(), ConfigurationErrors{}, Ds18b20Readings{}, 1U,
                page);
    TEST_ASSERT_EQUAL_UINT(3, count_occurrences(page, "○ No sensor"));
}

TEST_CASE("configuration page: a sensor names error is rendered",
          "[configuration_page]")
{
    ConfigurationErrors errors;
    errors.push_back(
        ConfigurationError{ConfigurationField::kSensorNames,
                           thermo::logic::kSensorNameDuplicateMessage});
    Page page;
    render_form(make_data(), errors, Ds18b20Readings{}, 1U, page);
    TEST_ASSERT_TRUE(
        contains(page, thermo::logic::kSensorNameDuplicateMessage));
    TEST_ASSERT_TRUE(contains(page, R"(class="error" role="alert")"));
}

TEST_CASE("configuration page: a stuck-low sensor bus error is rendered",
          "[configuration_page]")
{
    assert_sensor_error_page(Ds18b20Error::kBusStuckLow, "bus stuck low");
}

TEST_CASE("configuration page: a search no-response error is rendered",
          "[configuration_page]")
{
    assert_sensor_error_page(Ds18b20Error::kSearchNoResponse,
                             "no search response");
}

TEST_CASE("configuration page: a search non-termination error is rendered",
          "[configuration_page]")
{
    assert_sensor_error_page(Ds18b20Error::kSearchDidNotTerminate,
                             "search did not terminate");
}

TEST_CASE("configuration page: three maximum-length names fit the page",
          "[configuration_page]")
{
    auto data = make_data();
    add_mapping(data, "0102030405060708", std::string(32, 'A'));
    add_mapping(data, "1112131415161718", std::string(32, 'B'));
    add_mapping(data, "2122232425262728", std::string(32, 'C'));
    Page page;
    render_form(data, ConfigurationErrors{}, Ds18b20Readings{}, 1U, page);
    TEST_ASSERT_TRUE(contains(page, R"(name="sensor_name_0102030405060708")"));
    TEST_ASSERT_TRUE(contains(page, R"(name="sensor_name_2122232425262728")"));
    TEST_ASSERT_TRUE(page.size() < page.capacity());
}

// --- The success page --------------------------------------------------------

TEST_CASE("configuration page: the success page says the device is rebooting",
          "[configuration_page]")
{
    Page page;
    render_saved(7U, page);
    TEST_ASSERT_TRUE(contains(page, "rebooting"));
    TEST_ASSERT_TRUE(contains(page, "<p>Render #7</p>"));
    TEST_ASSERT_TRUE(contains(page, R"(href="/")"));
    TEST_ASSERT_TRUE(contains(page, R"(content="60; url=/")"));
}

// --- Field-name mapping ------------------------------------------------------

TEST_CASE("configuration page: form names round-trip through the enum",
          "[configuration_page]")
{
    using thermo::logic::configuration_page::configuration_field_from_name;
    using thermo::logic::configuration_page::form_field_name;

    for (std::size_t index = 0; index < thermo::logic::kConfigurationFieldCount;
         ++index) {
        const auto field = static_cast<ConfigurationField>(index);
        const auto name = form_field_name(field);
        TEST_ASSERT_FALSE(name.empty());
        const auto parsed = configuration_field_from_name(name);
        TEST_ASSERT_TRUE(parsed.has_value());
        TEST_ASSERT_EQUAL_INT(static_cast<int>(field),
                              static_cast<int>(*parsed));
    }

    TEST_ASSERT_FALSE(configuration_field_from_name("unknown").has_value());
}
