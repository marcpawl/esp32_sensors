// HTTPS destination probe for the connectivity test, and the sample POST.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>

namespace thermo::espidfcpp {

// Whether the response body was the receiver's success JSON. An enumeration
// rather than a bool so the outcome reads at the call site.
enum class ProbeBody : std::uint8_t { not_ok = 0, ok };

struct HttpProbeResult {
    // Final status after any redirects.
    int http_status = 0;
    ProbeBody body = ProbeBody::not_ok;
};

class HttpClient {
  public:
    // Performs one GET against `url`, following redirects, and returns the
    // final status plus whether the body is the receiver's `{"ok":true}`.
    // Apps Script answers success with a 302 to `script.googleusercontent.com`
    // and errors with HTTP 200 plus an HTML page, so the status alone is not a
    // reliable success test.
    //
    // `url` must be NUL-terminated and outlive the call; the caller passes a
    // configuration destination's `c_str()`. Returns the transport error from
    // `esp_http_client_perform()` when the request never completed.
    [[nodiscard]] std::expected<HttpProbeResult, esp_err_t> probe(
        char const* url,
        std::chrono::milliseconds timeout = std::chrono::seconds{10}) noexcept;

    // Performs one POST of `body_length` bytes from `body` to `url` with
    // `Content-Type: application/json`, following redirects as `probe()` does.
    // Returns `true` only when the final response is HTTP 200 whose body is
    // exactly `{"ok":true}`; a transport error, a non-200 status, or any other
    // body returns `false`. The outcome is logged.
    //
    // `url` and `body` must outlive the call and `body` need not be
    // NUL-terminated.
    [[nodiscard]] bool post(
        char const* url, char const* body, std::size_t body_length,
        std::chrono::milliseconds timeout = std::chrono::seconds{10}) noexcept;
};

}  // namespace thermo::espidfcpp
