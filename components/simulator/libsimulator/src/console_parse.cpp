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
        const ParseStatus status = skip_number(text, pos);
        if (status == ParseStatus::kSucceeded) {
            value.kind = ValueKind::kOther;
        }
        return status;
    }
    return ParseStatus::kFailed;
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
    return parsed;
}

}  // namespace thermo::simulator::detail
