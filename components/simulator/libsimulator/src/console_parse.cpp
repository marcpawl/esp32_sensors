// Parses one simulator console line into plain values.
//
// The protocol is a flat object with at most three fields, so a small scanner
// is enough. Using it instead of the vendored general-purpose JSON library
// keeps GCC's analyzer within its resource limit and makes the accepted wire
// format explicit.
#include "console_protocol_detail.hpp"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace thermo::simulator::detail {
namespace {

constexpr unsigned kMaxDepth = 16;

constexpr void skip_space(std::string_view text, std::size_t& pos) noexcept
{
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' ||
                                 text[pos] == '\n' || text[pos] == '\r')) {
        ++pos;
    }
}

// Reads a JSON string as a view of the input. Escapes are accepted, but the
// protocol's own keys and values need none, so the view is compared verbatim.
[[nodiscard]] constexpr ParseStatus parse_string(std::string_view text,
                                                 std::size_t& pos,
                                                 std::string_view& out) noexcept
{
    if (pos >= text.size() || text[pos] != '"') {
        return ParseStatus::kFailed;
    }
    ++pos;
    const std::size_t start = pos;
    while (pos < text.size()) {
        const unsigned char value = static_cast<unsigned char>(text[pos++]);
        if (value == '"') {
            out = text.substr(start, pos - start - 1);
            return ParseStatus::kSucceeded;
        }
        if (value == '\\') {
            if (pos >= text.size()) {
                return ParseStatus::kFailed;
            }
            const char escaped = text[pos++];
            if (escaped == 'u') {
                for (std::size_t i = 0; i < 4; ++i) {
                    if (pos >= text.size() ||
                        !((text[pos] >= '0' && text[pos] <= '9') ||
                          (text[pos] >= 'a' && text[pos] <= 'f') ||
                          (text[pos] >= 'A' && text[pos] <= 'F'))) {
                        return ParseStatus::kFailed;
                    }
                    ++pos;
                }
                continue;
            }
            switch (escaped) {
                case '"':
                case '\\':
                case '/':
                case 'b':
                case 'f':
                case 'n':
                case 'r':
                case 't':
                    break;
                default:
                    return ParseStatus::kFailed;
            }
            continue;
        }
        if (value < 0x20U) {
            return ParseStatus::kFailed;
        }
    }
    return ParseStatus::kFailed;
}

[[nodiscard]] constexpr ParseStatus skip_number(std::string_view text,
                                                std::size_t& pos) noexcept
{
    if (pos < text.size() && text[pos] == '-') {
        ++pos;
    }
    if (pos >= text.size()) {
        return ParseStatus::kFailed;
    }
    if (text[pos] == '0') {
        ++pos;
    } else if (text[pos] >= '1' && text[pos] <= '9') {
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
            ++pos;
        }
    } else {
        return ParseStatus::kFailed;
    }

    if (pos < text.size() && text[pos] == '.') {
        ++pos;
        if (pos >= text.size() || text[pos] < '0' || text[pos] > '9') {
            return ParseStatus::kFailed;
        }
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
            ++pos;
        }
    }
    if (pos < text.size() && (text[pos] == 'e' || text[pos] == 'E')) {
        ++pos;
        if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) {
            ++pos;
        }
        if (pos >= text.size() || text[pos] < '0' || text[pos] > '9') {
            return ParseStatus::kFailed;
        }
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
            ++pos;
        }
    }
    return ParseStatus::kSucceeded;
}

enum class ValueKind : std::uint8_t {
    kInvalid,
    kBool,
    kString,
    kOther,
};

struct JsonValue {
    ValueKind kind{ValueKind::kInvalid};
    SwitchValue boolean{SwitchValue::kOff};
    std::string_view text;
};

[[nodiscard]] constexpr ParseStatus parse_value(std::string_view text,
                                                std::size_t& pos,
                                                JsonValue& value,
                                                unsigned depth) noexcept;

[[nodiscard]] constexpr ParseStatus skip_object(std::string_view text,
                                                std::size_t& pos,
                                                unsigned depth) noexcept
{
    ++pos;
    skip_space(text, pos);
    if (pos < text.size() && text[pos] == '}') {
        ++pos;
        return ParseStatus::kSucceeded;
    }
    while (true) {
        std::string_view ignored_key;
        if (parse_string(text, pos, ignored_key) != ParseStatus::kSucceeded) {
            return ParseStatus::kFailed;
        }
        skip_space(text, pos);
        if (pos >= text.size() || text[pos] != ':') {
            return ParseStatus::kFailed;
        }
        ++pos;
        JsonValue ignored_value;
        if (parse_value(text, pos, ignored_value, depth + 1) !=
            ParseStatus::kSucceeded) {
            return ParseStatus::kFailed;
        }
        skip_space(text, pos);
        if (pos >= text.size()) {
            return ParseStatus::kFailed;
        }
        if (text[pos] == ',') {
            ++pos;
            skip_space(text, pos);
            continue;
        }
        if (text[pos] != '}') {
            return ParseStatus::kFailed;
        }
        ++pos;
        return ParseStatus::kSucceeded;
    }
}

[[nodiscard]] constexpr ParseStatus skip_array(std::string_view text,
                                               std::size_t& pos,
                                               unsigned depth) noexcept
{
    ++pos;
    skip_space(text, pos);
    if (pos < text.size() && text[pos] == ']') {
        ++pos;
        return ParseStatus::kSucceeded;
    }
    while (true) {
        JsonValue ignored_value;
        if (parse_value(text, pos, ignored_value, depth + 1) !=
            ParseStatus::kSucceeded) {
            return ParseStatus::kFailed;
        }
        skip_space(text, pos);
        if (pos >= text.size()) {
            return ParseStatus::kFailed;
        }
        if (text[pos] == ',') {
            ++pos;
            skip_space(text, pos);
            continue;
        }
        if (text[pos] != ']') {
            return ParseStatus::kFailed;
        }
        ++pos;
        return ParseStatus::kSucceeded;
    }
}

[[nodiscard]] constexpr ParseStatus parse_value(std::string_view text,
                                                std::size_t& pos,
                                                JsonValue& value,
                                                unsigned depth) noexcept
{
    skip_space(text, pos);
    if (pos >= text.size()) {
        return ParseStatus::kFailed;
    }
    if (text[pos] == '"') {
        value.kind = ValueKind::kString;
        return parse_string(text, pos, value.text);
    }
    if (text.compare(pos, 4, "true") == 0) {
        value.kind = ValueKind::kBool;
        value.boolean = SwitchValue::kOn;
        pos += 4;
        return ParseStatus::kSucceeded;
    }
    if (text.compare(pos, 5, "false") == 0) {
        value.kind = ValueKind::kBool;
        value.boolean = SwitchValue::kOff;
        pos += 5;
        return ParseStatus::kSucceeded;
    }
    if (text.compare(pos, 4, "null") == 0) {
        value.kind = ValueKind::kOther;
        pos += 4;
        return ParseStatus::kSucceeded;
    }
    if (depth >= kMaxDepth) {
        return ParseStatus::kFailed;
    }
    if (text[pos] == '{') {
        const ParseStatus status = skip_object(text, pos, depth);
        if (status == ParseStatus::kSucceeded) {
            value.kind = ValueKind::kOther;
        }
        return status;
    }
    if (text[pos] == '[') {
        const ParseStatus status = skip_array(text, pos, depth);
        if (status == ParseStatus::kSucceeded) {
            value.kind = ValueKind::kOther;
        }
        return status;
    }
    if (text[pos] == '-' || (text[pos] >= '0' && text[pos] <= '9')) {
        const std::size_t start = pos;
        const ParseStatus status = skip_number(text, pos);
        if (status == ParseStatus::kSucceeded) {
            value.kind = ValueKind::kOther;
            value.text = text.substr(start, pos - start);
        }
        return status;
    }
    return ParseStatus::kFailed;
}

[[nodiscard]] constexpr bool is_digit(char value) noexcept
{
    return value >= '0' && value <= '9';
}

[[nodiscard]] constexpr ParseStatus to_switch_field(const JsonValue& value,
                                                    SwitchField& field) noexcept
{
    SwitchValue parsed{SwitchValue::kOff};
    if (value.kind == ValueKind::kBool) {
        parsed = value.boolean;
    } else if (value.kind == ValueKind::kString) {
        if (value.text == "on") {
            parsed = SwitchValue::kOn;
        } else if (value.text == "off") {
            parsed = SwitchValue::kOff;
        } else {
            return ParseStatus::kFailed;
        }
    } else {
        return ParseStatus::kFailed;
    }
    field.presence = Presence::kPresent;
    field.value = parsed;
    return ParseStatus::kSucceeded;
}

[[nodiscard]] constexpr ParseStatus parse_hex_number(std::string_view text,
                                                     std::uint8_t& out) noexcept
{
    if (text.empty() || text.size() > 2) {
        return ParseStatus::kFailed;
    }
    std::uint8_t value = 0;
    for (const char character : text) {
        std::uint8_t digit = 0;
        if (character >= '0' && character <= '9') {
            digit = static_cast<std::uint8_t>(character - '0');
        } else if (character >= 'a' && character <= 'f') {
            digit = static_cast<std::uint8_t>(character - 'a' + 10);
        } else if (character >= 'A' && character <= 'F') {
            digit = static_cast<std::uint8_t>(character - 'A' + 10);
        } else {
            return ParseStatus::kFailed;
        }
        value = static_cast<std::uint8_t>(value * 16U + digit);
    }
    out = value;
    return ParseStatus::kSucceeded;
}

[[nodiscard]] ParseStatus parse_sensor_temperature(
    std::string_view text, std::size_t& pos,
    std::optional<std::int16_t>& out) noexcept
{
    skip_space(text, pos);
    if (text.compare(pos, 4, "null") == 0) {
        pos += 4;
        out = std::nullopt;
        return ParseStatus::kSucceeded;
    }
    const bool negative = pos < text.size() && text[pos] == '-';
    if (negative) {
        ++pos;
    }
    if (pos >= text.size() || !is_digit(text[pos])) {
        return ParseStatus::kFailed;
    }
    std::uint32_t whole = 0;
    if (text[pos] == '0') {
        ++pos;
    } else {
        while (pos < text.size() && is_digit(text[pos])) {
            whole = whole * 10U + static_cast<std::uint32_t>(text[pos] - '0');
            if (whole > 327U) {
                return ParseStatus::kFailed;
            }
            ++pos;
        }
    }
    std::uint32_t fraction = 0;
    std::size_t fraction_digits = 0;
    if (pos < text.size() && text[pos] == '.') {
        ++pos;
        if (pos >= text.size() || !is_digit(text[pos])) {
            return ParseStatus::kFailed;
        }
        while (pos < text.size() && is_digit(text[pos])) {
            ++fraction_digits;
            if (fraction_digits > 2) {
                return ParseStatus::kFailed;
            }
            fraction =
                fraction * 10U + static_cast<std::uint32_t>(text[pos] - '0');
            ++pos;
        }
    }
    if (pos < text.size() && (text[pos] == 'e' || text[pos] == 'E')) {
        return ParseStatus::kFailed;
    }
    if (fraction_digits == 1) {
        fraction *= 10U;
    }
    const std::int32_t centi =
        static_cast<std::int32_t>(whole * 100U + fraction);
    const std::int32_t signed_centi = negative ? -centi : centi;
    if (signed_centi < -32768 || signed_centi > 32767) {
        return ParseStatus::kFailed;
    }
    out = static_cast<std::int16_t>(signed_centi);
    return ParseStatus::kSucceeded;
}

[[nodiscard]] ParseStatus parse_bssid(std::string_view text,
                                      espidfcpp::Bssid& out) noexcept
{
    constexpr std::size_t kBssidTextLength = 17;
    if (text.size() != kBssidTextLength) {
        return ParseStatus::kFailed;
    }
    for (std::size_t i = 0; i < out.size(); ++i) {
        const std::size_t offset = i * 3;
        if (i != 0 && text[offset - 1] != ':') {
            return ParseStatus::kFailed;
        }
        std::uint8_t octet = 0;
        for (std::size_t digit = 0; digit < 2; ++digit) {
            const char character = text[offset + digit];
            std::uint8_t value = 0;
            if (character >= '0' && character <= '9') {
                value = static_cast<std::uint8_t>(character - '0');
            } else if (character >= 'a' && character <= 'f') {
                value = static_cast<std::uint8_t>(character - 'a' + 10);
            } else if (character >= 'A' && character <= 'F') {
                value = static_cast<std::uint8_t>(character - 'A' + 10);
            } else {
                return ParseStatus::kFailed;
            }
            octet = static_cast<std::uint8_t>(octet * 16U + value);
        }
        out[i] = octet;
    }
    return ParseStatus::kSucceeded;
}

[[nodiscard]] ParseStatus parse_rtc_channel(const JsonValue& value,
                                            std::uint8_t& out) noexcept
{
    if (value.kind != ValueKind::kOther || value.text.empty() ||
        value.text.size() > 2) {
        return ParseStatus::kFailed;
    }
    std::uint8_t channel = 0;
    for (const char character : value.text) {
        if (!is_digit(character)) {
            return ParseStatus::kFailed;
        }
        channel = static_cast<std::uint8_t>(
            channel * 10U + static_cast<std::uint8_t>(character - '0'));
        if (channel > 13) {
            return ParseStatus::kFailed;
        }
    }
    out = channel;
    return ParseStatus::kSucceeded;
}

[[nodiscard]] ParseStatus parse_rtc_ntp_time(const JsonValue& value,
                                             std::uint32_t& out) noexcept
{
    if (value.kind != ValueKind::kOther || value.text.empty() ||
        value.text.size() > 10) {
        return ParseStatus::kFailed;
    }
    std::uint64_t epoch = 0;
    for (const char character : value.text) {
        if (!is_digit(character)) {
            return ParseStatus::kFailed;
        }
        epoch = epoch * 10U + static_cast<std::uint64_t>(character - '0');
        if (epoch > 0xFFFFFFFFULL) {
            return ParseStatus::kFailed;
        }
    }
    out = static_cast<std::uint32_t>(epoch);
    return ParseStatus::kSucceeded;
}

[[nodiscard]] ParseStatus parse_sensors(std::string_view text,
                                        SensorFields& fields) noexcept
{
    fields.entries.clear();
    std::size_t pos = 0;
    skip_space(text, pos);
    if (pos >= text.size() || text[pos] != '[') {
        return ParseStatus::kFailed;
    }
    ++pos;
    skip_space(text, pos);
    if (pos < text.size() && text[pos] == ']') {
        ++pos;
        skip_space(text, pos);
        return pos == text.size() ? ParseStatus::kSucceeded
                                  : ParseStatus::kFailed;
    }
    while (pos < text.size()) {
        skip_space(text, pos);
        if (pos >= text.size() || text[pos] != '{') {
            return ParseStatus::kFailed;
        }
        ++pos;
        SensorEntry entry;
        bool has_number = false;
        bool has_temperature = false;
        skip_space(text, pos);
        if (pos < text.size() && text[pos] == '}') {
            return ParseStatus::kFailed;
        }
        while (true) {
            skip_space(text, pos);
            std::string_view key;
            if (parse_string(text, pos, key) != ParseStatus::kSucceeded) {
                return ParseStatus::kFailed;
            }
            skip_space(text, pos);
            if (pos >= text.size() || text[pos] != ':') {
                return ParseStatus::kFailed;
            }
            ++pos;
            if (key == "number") {
                if (has_number) {
                    return ParseStatus::kFailed;
                }
                skip_space(text, pos);
                std::string_view number_text;
                if (parse_string(text, pos, number_text) !=
                    ParseStatus::kSucceeded) {
                    return ParseStatus::kFailed;
                }
                if (parse_hex_number(number_text, entry.number) !=
                    ParseStatus::kSucceeded) {
                    return ParseStatus::kFailed;
                }
                has_number = true;
            } else if (key == "temperature") {
                if (has_temperature) {
                    return ParseStatus::kFailed;
                }
                if (parse_sensor_temperature(text, pos,
                                             entry.temperature_centi) !=
                    ParseStatus::kSucceeded) {
                    return ParseStatus::kFailed;
                }
                has_temperature = true;
            } else {
                return ParseStatus::kFailed;
            }
            skip_space(text, pos);
            if (pos >= text.size()) {
                return ParseStatus::kFailed;
            }
            if (text[pos] == ',') {
                ++pos;
                continue;
            }
            if (text[pos] == '}') {
                ++pos;
                break;
            }
            return ParseStatus::kFailed;
        }
        if (!has_number || !has_temperature) {
            return ParseStatus::kFailed;
        }
        for (const SensorEntry& existing : fields.entries) {
            if (existing.number == entry.number) {
                return ParseStatus::kFailed;
            }
        }
        if (!fields.entries.try_push_back(entry)) {
            return ParseStatus::kFailed;
        }
        skip_space(text, pos);
        if (pos >= text.size()) {
            return ParseStatus::kFailed;
        }
        if (text[pos] == ',') {
            ++pos;
            continue;
        }
        if (text[pos] == ']') {
            ++pos;
            break;
        }
        return ParseStatus::kFailed;
    }
    skip_space(text, pos);
    return pos == text.size() ? ParseStatus::kSucceeded : ParseStatus::kFailed;
}

}  // namespace

ParsedLine parse_line(std::string_view line) noexcept
{
    ParsedLine parsed;
    std::size_t pos = 0;
    skip_space(line, pos);
    if (pos >= line.size()) {
        parsed.error = ParseError::kMalformedJson;
        return parsed;
    }
    if (line[pos] != '{') {
        // A valid scalar or array reaches `apply()`, which reports it as a
        // non-object; malformed input is reported as malformed JSON.
        JsonValue root;
        if (parse_value(line, pos, root, 0) != ParseStatus::kSucceeded) {
            parsed.error = ParseError::kMalformedJson;
        } else {
            skip_space(line, pos);
            parsed.error = pos == line.size() ? ParseError::kDocumentNotObject
                                              : ParseError::kMalformedJson;
        }
        return parsed;
    }
    ++pos;
    skip_space(line, pos);

    if (pos < line.size() && line[pos] == '}') {
        ++pos;
    } else {
        while (true) {
            std::string_view key;
            if (parse_string(line, pos, key) != ParseStatus::kSucceeded) {
                parsed.error = ParseError::kMalformedJson;
                return parsed;
            }
            skip_space(line, pos);
            if (pos >= line.size() || line[pos] != ':') {
                parsed.error = ParseError::kMalformedJson;
                return parsed;
            }
            ++pos;

            const std::size_t value_start = pos;
            JsonValue value;
            if (parse_value(line, pos, value, 0) != ParseStatus::kSucceeded) {
                parsed.error = ParseError::kMalformedJson;
                return parsed;
            }
            if (key == "power") {
                // Keep parsing so malformed JSON later in the line takes
                // precedence over a bad field value, as the whole document is
                // parsed before any field was applied.
                if (to_switch_field(value, parsed.fields.power) ==
                    ParseStatus::kSucceeded) {
                    parsed.error = ParseError::kNone;
                } else {
                    parsed.error = ParseError::kInvalidPower;
                }
            } else if (key == "switch_config") {
                static_cast<void>(to_switch_field(value, parsed.fields.config));
            } else if (key == "switch_run") {
                static_cast<void>(to_switch_field(value, parsed.fields.run));
            } else if (key == "rtc_bssid") {
                parsed.rtc.presence = Presence::kPresent;
                if (value.kind == ValueKind::kString &&
                    parse_bssid(value.text, parsed.rtc.bssid) ==
                        ParseStatus::kSucceeded) {
                    parsed.rtc.bssid_presence = Presence::kPresent;
                }
            } else if (key == "rtc_channel") {
                parsed.rtc.presence = Presence::kPresent;
                if (parse_rtc_channel(value, parsed.rtc.channel) ==
                    ParseStatus::kSucceeded) {
                    parsed.rtc.channel_presence = Presence::kPresent;
                }
            } else if (key == "rtc_valid") {
                parsed.rtc.presence = Presence::kPresent;
                if (value.kind == ValueKind::kBool) {
                    parsed.rtc.valid = value.boolean == SwitchValue::kOn;
                    parsed.rtc.valid_presence = Presence::kPresent;
                }
            } else if (key == "rtc_ntp_time") {
                parsed.rtc.ntp_time_key = Presence::kPresent;
                if (parse_rtc_ntp_time(value, parsed.rtc.ntp_time) ==
                    ParseStatus::kSucceeded) {
                    parsed.rtc.ntp_time_presence = Presence::kPresent;
                }
            } else if (key == "sensors") {
                parsed.sensors.presence = Presence::kPresent;
                parsed.sensors_text =
                    line.substr(value_start, pos - value_start);
            }

            skip_space(line, pos);
            if (pos >= line.size()) {
                parsed.error = ParseError::kMalformedJson;
                return parsed;
            }
            if (line[pos] == ',') {
                ++pos;
                skip_space(line, pos);
                continue;
            }
            if (line[pos] != '}') {
                parsed.error = ParseError::kMalformedJson;
                return parsed;
            }
            ++pos;
            break;
        }
    }

    skip_space(line, pos);
    if (pos != line.size()) {
        parsed.error = ParseError::kMalformedJson;
    }
    if (parsed.error != ParseError::kMalformedJson &&
        parsed.sensors.presence == Presence::kPresent) {
        if (parse_sensors(parsed.sensors_text, parsed.sensors) !=
                ParseStatus::kSucceeded &&
            parsed.error == ParseError::kNone) {
            parsed.error = ParseError::kInvalidSensors;
        }
    }
    if (parsed.error != ParseError::kMalformedJson &&
        parsed.rtc.presence == Presence::kPresent &&
        (parsed.rtc.bssid_presence != Presence::kPresent ||
         parsed.rtc.channel_presence != Presence::kPresent ||
         parsed.rtc.valid_presence != Presence::kPresent) &&
        parsed.error == ParseError::kNone) {
        parsed.error = ParseError::kInvalidRtcData;
    }
    if (parsed.error != ParseError::kMalformedJson &&
        parsed.rtc.ntp_time_key == Presence::kPresent &&
        parsed.rtc.ntp_time_presence != Presence::kPresent &&
        parsed.error == ParseError::kNone) {
        parsed.error = ParseError::kInvalidRtcNtpTime;
    }
    return parsed;
}

}  // namespace thermo::simulator::detail
