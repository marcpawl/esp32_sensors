// The spreadsheet receiver's success contract.
//
// Part of the `liblogic` component. `espidfcpp::HttpClient` reports only the
// transport outcome and the response bytes; this layer owns the meaning that
// `doc/spreadsheet.md` gives a final 200 and the exact `{"ok":true}` body.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <string_view>

#include "espidfcpp/http_client.hpp"

namespace thermo::logic {

// The receiver's exact success body (`doc/spreadsheet.md`).
inline constexpr std::string_view kReceiverSuccessBody = R"({"ok":true})";

// True only for a final 200 whose complete, untruncated body is the success
// JSON. A truncated body is never compared, so a longer body cannot pass by
// prefix.
[[nodiscard]] constexpr bool is_receiver_success(
    espidfcpp::HttpClientResponse const& response) noexcept
{
    return response.http_status == 200 && !response.body_truncated &&
           response.body.size() == kReceiverSuccessBody.size() &&
           std::string_view(response.body.data(), response.body.size()) ==
               kReceiverSuccessBody;
}

}  // namespace thermo::logic
