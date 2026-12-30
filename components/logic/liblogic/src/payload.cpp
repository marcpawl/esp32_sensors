// Spreadsheet upload body formatting (§9).
//
// Part of the `liblogic` component so the firmware and the host tests share one
// implementation; free of ESP-IDF dependencies, so it builds for the `linux`
// target (the same rationale as `logic/src/temp_format.cpp`). The temperature
// serialization itself is `logic/temp_format.hpp`; this file owns only the
// §9.1 document structure and the JSON escaping.
#include "logic/payload.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>
#include <string_view>

#include "logic/temp_format.hpp"  // format_temp_c_x100, kTempNull
#include "utility/to_string.hpp"

namespace thermo::logic {
namespace {

constexpr char const* const kTag = "payload";

// Appends `s` as a JSON string literal, escaping the characters JSON requires
// and anything below U+0020. The device and sensor names come from the config
// page, so they are untrusted input and must not break the document.
constexpr void append_json_string(Payload& out, std::string_view s) noexcept
{
    out.push_back('"');
    for (const char c : s) {
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    // Non-printable control character: emit \u00XX.
                    constexpr char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(
                        kHex[(static_cast<unsigned char>(c) >> 4) & 0xF]);
                    out.push_back(kHex[static_cast<unsigned char>(c) & 0xF]);
                } else {
                    out.push_back(c);
                }
                break;
        }
    }
    out.push_back('"');
}

// Appends a temperature x100 as a §9.3 one-decimal JSON number, or `null`.
constexpr void append_temp(Payload& out, std::int16_t temp_c_x100) noexcept
{
    if (temp_c_x100 == kTempNull) {
        out += "null";
        return;
    }
    out += format_temp_c_x100(temp_c_x100).c_str();
}

}  // namespace

[[nodiscard]] Payload build_json(SensorsSample const& sample) noexcept
{
    Payload out;

    out += "{\"samples\":[{\"timestamp\":";
    utility::append_uint(out,
                         static_cast<std::uint32_t>(
                             sample.sample_time_.time_since_epoch().count()));
    out += ",\"sensors\":[";

    bool first = true;
    // Emits one `{"name":…,"value":…}` pair, omitting a missing reading. The
    // receiver rejects non-numeric values and treats a missing name as a blank
    // cell, so `kTempNull` is dropped rather than sent as `null`.
    auto append_pair = [&out, &first](std::string_view name,
                                      std::int16_t temp_c_x100) {
        if (temp_c_x100 == kTempNull) {
            return;
        }
        if (!first) {
            out.push_back(',');
        }
        first = false;
        out += "{\"name\":";
        append_json_string(out, name);
        out += ",\"value\":";
        append_temp(out, temp_c_x100);
        out.push_back('}');
    };

    append_pair("chip", sample.chip_temperature_.raw());

    for (std::size_t i = 0; i < sample.temperature_sensors_.size(); ++i) {
        const SensorReading& reading = sample.temperature_sensors_[i];
        if (reading.temperature_.raw() == kTempNull) {
            continue;
        }
        if (!first) {
            out.push_back(',');
        }
        first = false;
        out += "{\"name\":";
        if (reading.name_.empty()) {
            out += "\"sensor";
            utility::append_uint(out, static_cast<std::uint32_t>(i + 1));
            out.push_back('"');
        } else {
            append_json_string(out, reading.name_.c_str());
        }
        out += ",\"value\":";
        append_temp(out, reading.temperature_.raw());
        out.push_back('}');
    }

    out += "]}]}";

    ESP_LOGI(kTag, "%s", out.c_str());
    return out;
}

}  // namespace thermo::logic
