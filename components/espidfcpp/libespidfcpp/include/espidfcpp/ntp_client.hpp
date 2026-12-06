// NTP time acquisition with a per-run completion check.
//
// The legacy SNTP client considered "the clock looks plausible" a success,
// which makes every later run pass even against a dead server. This wrapper
// registers a sync callback before starting SNTP and returns only when *this*
// call's exchange completed, so a timeout is reported as such.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <cstdint>
#include <expected>
#include <string_view>

namespace thermo::espidfcpp {

class NtpClient {
  public:
    // Synchronizes from `host`, which may be a host name or an IPv4 address,
    // and returns the epoch the server reported. A successful call also sets
    // the system clock (SNTP does that before invoking the callback). SNTP is
    // stopped again on every path, including timeout.
    //
    // Returns ESP_ERR_INVALID_ARG for an empty or over-long host,
    // ESP_ERR_TIMEOUT when no exchange completes within `timeout`, and
    // ESP_FAIL if the callback carried no usable time. Not safe to call from
    // the SNTP or WiFi event task.
    [[nodiscard]] std::expected<std::uint32_t, esp_err_t> sync(
        std::string_view host,
        std::chrono::milliseconds timeout = std::chrono::seconds{10}) noexcept;
};

}  // namespace thermo::espidfcpp
