// Firmware version identity and GitHub release-tag comparison.
#include "logic/firmware_version.hpp"

#include <cstddef>

namespace thermo::logic {
namespace {

// Parses one non-empty unsigned decimal component, rejecting overflow.
[[nodiscard]] std::optional<std::uint32_t> parse_digits(
    std::string_view digits) noexcept
{
    if (digits.empty()) {
        return std::nullopt;
    }
    std::uint32_t value = 0;
    for (const char c : digits) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        constexpr std::uint32_t kMax = 0xFFFFFFFFU;
        const auto digit = static_cast<std::uint32_t>(c - '0');
        if (value > (kMax - digit) / 10U) {
            return std::nullopt;
        }
        value = value * 10U + digit;
    }
    return value;
}

// Reads a decimal component ending at '.' or '-', or at the end of the text.
[[nodiscard]] std::optional<std::uint32_t> parse_component(
    std::string_view text, std::size_t& cursor) noexcept
{
    const std::size_t start = cursor;
    while (cursor < text.size() && text[cursor] >= '0' && text[cursor] <= '9') {
        ++cursor;
    }
    if (cursor == start) {
        return std::nullopt;
    }
    const auto value = parse_digits(text.substr(start, cursor - start));
    if (!value.has_value()) {
        cursor = start;
    }
    return value;
}

[[nodiscard]] bool valid_date(std::uint32_t date) noexcept
{
    const std::uint32_t year = date / 10000U;
    const std::uint32_t month = (date / 100U) % 100U;
    const std::uint32_t day = date % 100U;
    return year != 0 && month >= 1U && month <= 12U && day >= 1U && day <= 31U;
}

}  // namespace

[[nodiscard]] std::optional<ReleaseTag> parse_release_tag(
    std::string_view text) noexcept
{
    if (text.size() < 2 || text[0] != 'v') {
        return std::nullopt;
    }
    std::size_t cursor = 1;
    ReleaseTag tag;
    const auto major = parse_component(text, cursor);
    if (!major.has_value()) {
        return std::nullopt;
    }
    tag.major_ = *major;
    if (cursor >= text.size() || text[cursor] != '.') {
        return std::nullopt;
    }
    ++cursor;
    const auto minor = parse_component(text, cursor);
    if (!minor.has_value()) {
        return std::nullopt;
    }
    tag.minor_ = *minor;
    if (cursor < text.size() && text[cursor] == '.') {
        ++cursor;
        const auto patch = parse_component(text, cursor);
        if (!patch.has_value()) {
            return std::nullopt;
        }
        tag.patch_ = *patch;
    }
    if (cursor >= text.size() || text[cursor] != '-') {
        return std::nullopt;
    }
    ++cursor;
    if (cursor + 8 != text.size()) {
        return std::nullopt;
    }
    const auto date = parse_digits(text.substr(cursor));
    if (!date.has_value() || !valid_date(*date)) {
        return std::nullopt;
    }
    tag.date_ = *date;
    return tag;
}

[[nodiscard]] bool is_newer_release(std::string_view current,
                                    std::string_view candidate) noexcept
{
    const std::optional<ReleaseTag> current_tag = parse_release_tag(current);
    const std::optional<ReleaseTag> candidate_tag =
        parse_release_tag(candidate);
    if (!current_tag.has_value() || !candidate_tag.has_value()) {
        return false;
    }
    return *candidate_tag > *current_tag;
}

}  // namespace thermo::logic
