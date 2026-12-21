// Software implementation of the ESP-IDF HTTPS OTA calls used by
// `espidfcpp::apply_https_ota` and `espidfcpp::mark_running_image_valid` on
// the linux target.
#include "hal_stub/ota_stub.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_https_ota.h"
#include "esp_ota_ops.h"
#pragma GCC diagnostic pop

// NOLINTEND

namespace thermo::ota_stub {
namespace {

State& mutable_state() noexcept
{
    static State state{};
    return state;
}

}  // namespace

void reset() noexcept
{
    mutable_state() = State{};
}

void set_apply_result(esp_err_t result) noexcept
{
    mutable_state().apply_result = result;
}

void set_mark_valid_result(esp_err_t result) noexcept
{
    mutable_state().mark_valid_result = result;
}

State const& state() noexcept
{
    return mutable_state();
}

}  // namespace thermo::ota_stub

extern "C" esp_err_t esp_https_ota(esp_https_ota_config_t const* ota_config)
{
    auto& state = thermo::ota_stub::mutable_state();
    ++state.apply_calls;
    if (ota_config == nullptr || ota_config->http_config == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    char const* const url = ota_config->http_config->url;
    if (url == nullptr || url[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    state.url = url;
    return state.apply_result;
}

extern "C" esp_err_t esp_ota_mark_app_valid_cancel_rollback(void)
{
    auto& state = thermo::ota_stub::mutable_state();
    ++state.mark_valid_calls;
    return state.mark_valid_result;
}
