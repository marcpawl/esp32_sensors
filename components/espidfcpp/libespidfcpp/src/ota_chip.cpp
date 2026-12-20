// Chip-side HTTPS OTA wrapper over ESP-IDF's esp_https_ota APIs.
#include "espidfcpp/ota.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_crt_bundle.h"
#include "esp_err.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>

namespace thermo::espidfcpp {
namespace {

constexpr char const* kTag = "ota";

}  // namespace

[[nodiscard]] OtaApplyResult apply_https_ota(char const* url) noexcept
{
    if (url == nullptr || url[0] == '\0') {
        ESP_LOGE(kTag, "OTA update URL is empty");
        return OtaApplyResult::failed;
    }

    esp_http_client_config_t http_config{};
    http_config.url = url;
    http_config.crt_bundle_attach = esp_crt_bundle_attach;
    http_config.timeout_ms =
        static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::seconds{30})
                             .count());
    http_config.keep_alive_enable = true;
    http_config.buffer_size = 4096;

    esp_https_ota_config_t ota_config{};
    ota_config.http_config = &http_config;

    const esp_err_t error = esp_https_ota(&ota_config);
    if (error != ESP_OK) {
        ESP_LOGE(kTag, "OTA update from '%s' failed: %s", url,
                 esp_err_to_name(error));
        return OtaApplyResult::failed;
    }
    ESP_LOGI(kTag, "OTA update from '%s' applied", url);
    return OtaApplyResult::applied;
}

void mark_running_image_valid() noexcept
{
    const esp_err_t error = esp_ota_mark_app_valid_cancel_rollback();
    if (error != ESP_OK) {
        ESP_LOGW(kTag, "Could not mark the running image valid: %s",
                 esp_err_to_name(error));
    }
}

}  // namespace thermo::espidfcpp
