// HTTP response transport for the connectivity probe and the sample POST.
//
// This wrapper reports what the transport produced: the final status and a
// bounded copy of the body. It deliberately does not decide what a body means;
// the application layer owns the receiver's success contract.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <cstddef>
#include <expected>
#include <variant>

#include "utility/static_string.hpp"

namespace thermo::espidfcpp {

// Bytes of the response body kept for the caller. Enough to compare the
// receiver's success JSON and to log the beginning of an HTML fault page.
inline constexpr std::size_t kHttpClientResponseBodyCapacity = 256;

// One completed HTTP exchange: the final status after any redirects and the
// first bytes of the response body.
struct HttpClientResponse {
    // Final status after any redirects; 0 when the request never completed.
    int http_status = 0;
    // The final response body, up to `kHttpClientResponseBodyCapacity` bytes.
    utility::static_string<kHttpClientResponseBodyCapacity> body;
    // True when the body was longer than the capacity, so `body` is a prefix.
    bool body_truncated = false;
};

// The request never completed (connection, TLS, timeout, ...).
struct HttpTransportError {
    esp_err_t error = ESP_FAIL;
    // Status 0 and whatever body bytes arrived before the failure.
    HttpClientResponse response;
};

// The request completed with a non-2xx final status.
struct HttpStatusError {
    HttpClientResponse response;
};

using HttpError = std::variant<HttpTransportError, HttpStatusError>;
using HttpResult = std::expected<HttpClientResponse, HttpError>;

class HttpClient {
  public:
    // Performs one GET against `url`, following redirects.
    //
    // Returns the completed 2xx response as a value. A transport error returns
    // `HttpTransportError`; a completed non-2xx status returns
    // `HttpStatusError`. The body is not interpreted.
    //
    // `url` must be NUL-terminated and outlive the call; the caller passes a
    // configuration destination's `c_str()`.
    [[nodiscard]] HttpResult probe(
        char const* url,
        std::chrono::milliseconds timeout = std::chrono::seconds{10}) noexcept;

    // Performs one POST of `body_length` bytes from `body` to `url` with
    // `Content-Type: application/json`. Redirects are followed manually because
    // `esp_http_client` keeps POST across every redirect status: 301/302/303
    // become GET, while 307/308 replay the POST, up to five hops. The result
    // has the same shape as `probe()`: a 2xx value, or an `HttpTransportError`
    // / `HttpStatusError`; the body is not interpreted.
    //
    // `url` and `body` must outlive the call and `body` need not be
    // NUL-terminated.
    [[nodiscard]] HttpResult post(
        char const* url, char const* body, std::size_t body_length,
        std::chrono::milliseconds timeout = std::chrono::seconds{10}) noexcept;
};

}  // namespace thermo::espidfcpp
