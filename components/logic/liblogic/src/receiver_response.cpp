// The spreadsheet receiver's response parser and update decision.
#include "logic/receiver_response.hpp"

#include <cstddef>
#include <string_view>

namespace thermo::logic {
namespace {

inline constexpr std::string_view kLatestPrefix = R"({"ok":true,"latest":")";
inline constexpr std::string_view kLatestSuffix = R"("})";

}  // namespace

[[nodiscard]] ReceiverResponse parse_receiver_response(
    espidfcpp::HttpClientResponse const& response) noexcept
{
    ReceiverResponse parsed;
    if (response.http_status != 200 || response.body_truncated) {
        return parsed;
    }

    std::string_view const body(response.body.data(), response.body.size());
    if (body == kReceiverSuccessBody) {
        parsed.outcome = ReceiverOutcome::ok;
        return parsed;
    }

    if (body.size() < kLatestPrefix.size() + kLatestSuffix.size() ||
        !body.starts_with(kLatestPrefix) || !body.ends_with(kLatestSuffix)) {
        return parsed;
    }

    const std::size_t tag_length =
        body.size() - kLatestPrefix.size() - kLatestSuffix.size();
    if (tag_length == 0 || tag_length > kMaxReceiverReleaseTagLength) {
        return parsed;
    }

    const std::string_view tag = body.substr(kLatestPrefix.size(), tag_length);
    const std::optional<ReleaseTag> release = parse_release_tag(tag);
    if (!release.has_value()) {
        return parsed;
    }

    parsed.latest_tag.append(tag.data(), tag.size());
    parsed.latest = *release;
    parsed.outcome = ReceiverOutcome::ok;
    return parsed;
}

[[nodiscard]] bool is_update_available(
    ReceiverResponse const& response, std::string_view current_version) noexcept
{
    if (response.outcome != ReceiverOutcome::ok ||
        !response.latest.has_value()) {
        return false;
    }
    const std::optional<ReleaseTag> current =
        parse_release_tag(current_version);
    if (!current.has_value()) {
        return false;
    }
    return *response.latest > *current;
}

}  // namespace thermo::logic
