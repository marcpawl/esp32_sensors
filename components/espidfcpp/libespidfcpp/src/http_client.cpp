// HTTP response transport over `esp_http_client`.
#include "espidfcpp/http_client.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>

namespace thermo::espidfcpp {
namespace {

constexpr char const* kTag = "http_client";

// Enough for response headers; the body is captured separately.
constexpr int kBufferSize = 512;

struct BodyCapture {
    char data[kHttpClientResponseBodyCapacity]{};
    std::size_t size = 0;
    bool truncated = false;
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
        if (capture->size < kHttpClientResponseBodyCapacity) {
            capture->data[capture->size++] = bytes[index];
        } else {
            capture->truncated = true;
        }
    }
    return ESP_OK;
}

// The client configuration shared by GET and POST. `capture` must outlive the
// client, which points its `user_data` at it.
esp_http_client_config_t make_config(char const* url,
                                     esp_http_client_method_t method,
                                     std::chrono::milliseconds timeout,
                                     BodyCapture& capture,
                                     bool auto_redirect) noexcept
{
    esp_http_client_config_t config{};
    config.url = url;
    config.method = method;
    config.timeout_ms = static_cast<int>(timeout.count());
    config.disable_auto_redirect = !auto_redirect;
    config.max_redirection_count = 5;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.buffer_size = kBufferSize;
    config.buffer_size_tx = kBufferSize;
    config.user_data = &capture;
    config.event_handler = capture_body;
    return config;
}

esp_http_client_handle_t create_client(
    char const* url, esp_http_client_method_t method, char const* body,
    std::size_t body_length, std::chrono::milliseconds timeout,
    BodyCapture& capture, bool auto_redirect) noexcept
{
    esp_http_client_config_t const config =
        make_config(url, method, timeout, capture, auto_redirect);

    esp_http_client_handle_t const client = esp_http_client_init(&config);
    if (client == nullptr) {
        ESP_LOGE(kTag, "could not create a client for '%s'", url);
        return nullptr;
    }

    if (method == HTTP_METHOD_POST) {
        (void)esp_http_client_set_header(client, "Content-Type",
                                         "application/json");
        (void)esp_http_client_set_post_field(client, body,
                                             static_cast<int>(body_length));
    }
    return client;
}

HttpClientResponse make_response(int status,
                                 BodyCapture const& capture) noexcept
{
    HttpClientResponse response;
    response.http_status = status;
    response.body_truncated = capture.truncated;
    response.body.append(capture.data, capture.size);
    return response;
}

// Classifies one performed request. The body is never interpreted: a 2xx is a
// value and a non-2xx is a status error, whatever either body says.
HttpResult make_result(esp_err_t err, char const* url, int status,
                       BodyCapture const& capture) noexcept
{
    HttpClientResponse response = make_response(status, capture);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "request to '%s' failed: %s", url, esp_err_to_name(err));
        return std::unexpected(HttpTransportError{err, response});
    }
    if (status < 200 || status >= 300) {
        return std::unexpected(HttpStatusError{response});
    }
    return response;
}

}  // namespace

HttpResult HttpClient::probe(char const* url,
                             std::chrono::milliseconds timeout) noexcept
{
    if (url == nullptr || url[0] == '\0') {
        return std::unexpected(HttpTransportError{ESP_ERR_INVALID_ARG, {}});
    }

    BodyCapture capture;
    esp_http_client_handle_t const client =
        create_client(url, HTTP_METHOD_GET, nullptr, 0, timeout, capture, true);
    if (client == nullptr) {
        return make_result(ESP_FAIL, url, 0, capture);
    }

    esp_err_t const err = esp_http_client_perform(client);
    int const status =
        err == ESP_OK ? esp_http_client_get_status_code(client) : 0;
    (void)esp_http_client_cleanup(client);
    return make_result(err, url, status, capture);
}

HttpResult HttpClient::post(char const* url, char const* body,
                            std::size_t body_length,
                            std::chrono::milliseconds timeout) noexcept
{
    if (url == nullptr || url[0] == '\0' || body == nullptr) {
        return std::unexpected(HttpTransportError{ESP_ERR_INVALID_ARG, {}});
    }

    BodyCapture capture;
    esp_http_client_handle_t const client = create_client(
        url, HTTP_METHOD_POST, body, body_length, timeout, capture, false);
    if (client == nullptr) {
        return make_result(ESP_FAIL, url, 0, capture);
    }

    esp_err_t err = ESP_OK;
    int status = 0;
    for (;;) {
        capture = {};
        err = esp_http_client_perform(client);
        status = err == ESP_OK ? esp_http_client_get_status_code(client) : 0;
        if (err != ESP_OK) {
            break;
        }

        bool const switch_to_get =
            status == 301 || status == 302 || status == 303;
        bool const preserve_post = status == 307 || status == 308;
        if (!switch_to_get && !preserve_post) {
            break;
        }
        if (esp_http_client_set_redirection(client) != ESP_OK) {
            break;
        }
        if (switch_to_get) {
            (void)esp_http_client_set_method(client, HTTP_METHOD_GET);
            (void)esp_http_client_set_post_field(client, nullptr, 0);
        }
    }

    HttpResult const result = make_result(err, url, status, capture);
    (void)esp_http_client_cleanup(client);
    return result;
}

}  // namespace thermo::espidfcpp
