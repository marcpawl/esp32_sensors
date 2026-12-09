// HTTPS destination probe over `esp_http_client`.
#include "espidfcpp/http_client.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <string_view>

namespace thermo::espidfcpp {
namespace {

constexpr char const* kTag = "http_client";

// Enough for response headers; the body is captured separately.
constexpr int kBufferSize = 512;

// The receiver's success body, exactly as `doc/spreadsheet.md` defines it.
constexpr std::string_view kSuccessBody = R"({"ok":true})";

// Capture one byte past the success body so an unexpected suffix is detected
// rather than silently truncated to a match.
constexpr std::size_t kCaptureCapacity = kSuccessBody.size() + 1;

enum class CaptureLimit : std::uint8_t { not_exceeded = 0, exceeded };

struct BodyCapture {
    char data[kCaptureCapacity]{};
    std::size_t size = 0;
    CaptureLimit limit = CaptureLimit::not_exceeded;
};

esp_err_t capture_body(esp_http_client_event_t* event) noexcept
{
    if (event->event_id != HTTP_EVENT_ON_DATA || event->user_data == nullptr) {
        return ESP_OK;
    }
    auto* const capture = static_cast<BodyCapture*>(event->user_data);
    auto const* const bytes = static_cast<char const*>(event->data);
    const std::size_t length = static_cast<std::size_t>(event->data_len);
    for (std::size_t index = 0; index < length; ++index) {
        if (capture->size < kCaptureCapacity) {
            capture->data[capture->size++] = bytes[index];
        } else {
            capture->limit = CaptureLimit::exceeded;
        }
    }
    return ESP_OK;
}

// The client configuration shared by GET and POST. `capture` must outlive the
// client, which points its `user_data` at it.
esp_http_client_config_t make_config(char const* url,
                                     esp_http_client_method_t method,
                                     std::chrono::milliseconds timeout,
                                     BodyCapture& capture) noexcept
{
    esp_http_client_config_t config{};
    config.url = url;
    config.method = method;
    config.timeout_ms = static_cast<int>(timeout.count());
    config.disable_auto_redirect = false;
    config.max_redirection_count = 5;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.buffer_size = kBufferSize;
    config.buffer_size_tx = kBufferSize;
    config.user_data = &capture;
    config.event_handler = capture_body;
    return config;
}

// Whether the captured body is exactly the receiver's success JSON.
bool capture_is_ok(BodyCapture const& capture) noexcept
{
    return capture.limit == CaptureLimit::not_exceeded &&
           std::string_view(capture.data, capture.size) == kSuccessBody;
}

}  // namespace

std::expected<HttpProbeResult, esp_err_t> HttpClient::probe(
    char const* url, std::chrono::milliseconds timeout) noexcept
{
    if (url == nullptr || url[0] == '\0') {
        return std::unexpected(ESP_ERR_INVALID_ARG);
    }

    BodyCapture capture;
    esp_http_client_config_t const config =
        make_config(url, HTTP_METHOD_GET, timeout, capture);

    esp_http_client_handle_t const client = esp_http_client_init(&config);
    if (client == nullptr) {
        ESP_LOGE(kTag, "could not create a client for '%s'", url);
        return std::unexpected(ESP_FAIL);
    }

    esp_err_t const err = esp_http_client_perform(client);
    int const status =
        err == ESP_OK ? esp_http_client_get_status_code(client) : 0;
    (void)esp_http_client_cleanup(client);

    if (err != ESP_OK) {
        ESP_LOGW(kTag, "request to '%s' failed: %s", url, esp_err_to_name(err));
        return std::unexpected(err);
    }
    if (status <= 0) {
        return std::unexpected(ESP_FAIL);
    }

    HttpProbeResult result;
    result.http_status = status;
    if (capture_is_ok(capture)) {
        result.body = ProbeBody::ok;
    }
    return result;
}

bool HttpClient::post(char const* url, char const* body,
                      std::size_t body_length,
                      std::chrono::milliseconds timeout) noexcept
{
    if (url == nullptr || url[0] == '\0' || body == nullptr) {
        ESP_LOGE(kTag, "invalid POST argument");
        return false;
    }

    BodyCapture capture;
    esp_http_client_config_t const config =
        make_config(url, HTTP_METHOD_POST, timeout, capture);

    esp_http_client_handle_t const client = esp_http_client_init(&config);
    if (client == nullptr) {
        ESP_LOGE(kTag, "could not create a client for '%s'", url);
        return false;
    }

    (void)esp_http_client_set_header(client, "Content-Type",
                                     "application/json");
    (void)esp_http_client_set_post_field(client, body,
                                         static_cast<int>(body_length));

    esp_err_t const err = esp_http_client_perform(client);
    int const status =
        err == ESP_OK ? esp_http_client_get_status_code(client) : 0;
    (void)esp_http_client_cleanup(client);

    if (err != ESP_OK) {
        ESP_LOGW(kTag, "POST to '%s' failed: %s", url, esp_err_to_name(err));
        return false;
    }

    bool const ok = status == 200 && capture_is_ok(capture);
    if (ok) {
        ESP_LOGI(kTag, "POST to '%s' succeeded", url);
    } else {
        ESP_LOGW(kTag, "POST to '%s' returned status %d and body '%.*s'", url,
                 status, static_cast<int>(capture.size), capture.data);
    }
    return ok;
}

}  // namespace thermo::espidfcpp
