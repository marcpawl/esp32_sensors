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

namespace thermo::espidfcpp {
namespace {

constexpr char const* kTag = "http_client";

// Enough for response headers; the body is never read.
constexpr int kBufferSize = 512;

}  // namespace

std::expected<int, esp_err_t> HttpClient::probe(
    char const* url, std::chrono::milliseconds timeout) noexcept
{
    if (url == nullptr || url[0] == '\0') {
        return std::unexpected(ESP_ERR_INVALID_ARG);
    }

    esp_http_client_config_t config{};
    config.url = url;
    config.method = HTTP_METHOD_GET;
    config.timeout_ms = static_cast<int>(timeout.count());
    config.disable_auto_redirect = true;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.buffer_size = kBufferSize;
    config.buffer_size_tx = kBufferSize;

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
    return status;
}

}  // namespace thermo::espidfcpp
