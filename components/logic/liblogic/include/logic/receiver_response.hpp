// The spreadsheet receiver's response contract.
//
// Part of the `liblogic` component. `espidfcpp::HttpClient` reports only the
// transport outcome and the response bytes; this layer owns the meaning that
// `doc/spreadsheet.md` gives a final 200 and its compact success body. The
// body may also carry the latest stable firmware release tag, which the
// device compares with its embedded version before offering an update.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "espidfcpp/http_client.hpp"
#include "logic/firmware_version.hpp"
#include "utility/static_string.hpp"

namespace thermo::logic {

// Longest tag accepted by `parse_release_tag`: three 32-bit decimal
// components, dots, the leading `v`, the `-`, and the eight-digit date.
inline constexpr std::size_t kMaxReceiverReleaseTagLength = 42;

// The receiver's plain success body (`doc/spreadsheet.md`).
inline constexpr std::string_view kReceiverSuccessBody = R"({"ok":true})";

// The receiver's exact success outcomes.
enum class ReceiverOutcome : std::uint8_t { failed = 0, ok };

// A parsed receiver response. `latest` and `latest_tag` are present only when
// the body carried a valid release tag; the exact tag text is kept because
// the release URL names it verbatim.
struct ReceiverResponse {
    ReceiverOutcome outcome = ReceiverOutcome::failed;
    std::optional<ReleaseTag> latest{};
    utility::static_string<kMaxReceiverReleaseTagLength> latest_tag{};
};

// Parses a final, complete 200 body. Accepts exactly `{"ok":true}` or
// `{"ok":true,"latest":"<valid-release-tag>"}`; any other status, body shape,
// extra field, invalid tag, or truncated body is a failure.
[[nodiscard]] ReceiverResponse parse_receiver_response(
    espidfcpp::HttpClientResponse const& response) noexcept;

// True only when `response` succeeded and reports a release strictly newer
// than `current_version`. Equal, older, downgrading, missing, and unparseable
// versions are never offered as updates.
[[nodiscard]] bool is_update_available(
    ReceiverResponse const& response,
    std::string_view current_version = kFirmwareVersion) noexcept;

}  // namespace thermo::logic
