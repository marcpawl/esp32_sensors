// HTTPS destination probe for the connectivity test.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <expected>

namespace thermo::espidfcpp {

class HttpClient {
  public:
    // Performs one GET against `url` and returns the HTTP status. Any status a
    // completed exchange produced counts, including 403 and 404: the test is
    // whether TLS and the request made it through, not what the server said.
    // Redirects are not followed, so an intercepted or moved URL still
    // completes promptly.
    //
    // `url` must be NUL-terminated and outlive the call; the caller passes a
    // configuration destination's `c_str()`. Returns the transport error from
    // `esp_http_client_perform()` on failure.
    [[nodiscard]] std::expected<int, esp_err_t> probe(
        char const* url,
        std::chrono::milliseconds timeout = std::chrono::seconds{10}) noexcept;
};

}  // namespace thermo::espidfcpp
