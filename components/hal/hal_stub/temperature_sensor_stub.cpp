// Software model of the ESP-IDF temperature-sensor driver for the linux
// target.
//
// `esp_driver_tsens` registers an empty component on `linux`, so neither its
// sources nor its headers are available there. This file implements the same
// entry points as the driver and mirrors its single-install state machine:
// one sensor at a time, enabled only after `install()`, and a read only while
// enabled. The die temperature and an injected read failure are held in
// software; the hooks in `hal_stub/temperature_sensor_stub.hpp` control them.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "driver/temperature_sensor.h"
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>

#include "hal_stub/temperature_sensor_stub.hpp"

// The mirrored header keeps the handle type opaque. The model needs a stable
// address to hand back as that handle; all of its state lives in `model()`.
struct temperature_sensor_obj_t {};

namespace {

constexpr float kDefaultCelsius = 25.0f;

enum class Fsm : std::uint8_t { disabled = 0, enabled };

struct Model {
    temperature_sensor_handle_t installed = nullptr;
    Fsm fsm = Fsm::disabled;
    float celsius = kDefaultCelsius;
    esp_err_t read_error = ESP_OK;
};

Model& model() noexcept
{
    static Model instance;
    return instance;
}

temperature_sensor_obj_t& sensor_object() noexcept
{
    static temperature_sensor_obj_t object;
    return object;
}

}  // namespace

extern "C" esp_err_t temperature_sensor_install(
    const temperature_sensor_config_t* tsens_config,
    temperature_sensor_handle_t* ret_tsens)
{
    if (tsens_config == nullptr || ret_tsens == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = model();
    if (state.installed != nullptr) {
        return ESP_ERR_INVALID_STATE;
    }
    state.installed = &sensor_object();
    state.fsm = Fsm::disabled;
    *ret_tsens = state.installed;
    return ESP_OK;
}

extern "C" esp_err_t temperature_sensor_uninstall(
    temperature_sensor_handle_t tsens)
{
    if (tsens == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = model();
    if (tsens != state.installed || state.fsm == Fsm::enabled) {
        return ESP_ERR_INVALID_STATE;
    }
    state.installed = nullptr;
    return ESP_OK;
}

extern "C" esp_err_t temperature_sensor_enable(
    temperature_sensor_handle_t tsens)
{
    if (tsens == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = model();
    if (tsens != state.installed || state.fsm == Fsm::enabled) {
        return ESP_ERR_INVALID_STATE;
    }
    state.fsm = Fsm::enabled;
    return ESP_OK;
}

extern "C" esp_err_t temperature_sensor_disable(
    temperature_sensor_handle_t tsens)
{
    if (tsens == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = model();
    if (tsens != state.installed || state.fsm != Fsm::enabled) {
        return ESP_ERR_INVALID_STATE;
    }
    state.fsm = Fsm::disabled;
    return ESP_OK;
}

extern "C" esp_err_t temperature_sensor_get_celsius(
    temperature_sensor_handle_t tsens, float* out_celsius)
{
    if (tsens == nullptr || out_celsius == nullptr) {
        return ESP_ERR_INVALID_ARG;
    }
    auto& state = model();
    if (tsens != state.installed || state.fsm != Fsm::enabled) {
        return ESP_ERR_INVALID_STATE;
    }
    if (state.read_error != ESP_OK) {
        return state.read_error;
    }
    *out_celsius = state.celsius;
    return ESP_OK;
}

namespace thermo::hal::stub {

void temperature_sensor_stub_reset() noexcept
{
    auto& state = model();
    state.installed = nullptr;
    state.fsm = Fsm::disabled;
    state.celsius = kDefaultCelsius;
    state.read_error = ESP_OK;
}

void temperature_sensor_stub_set_celsius(float celsius) noexcept
{
    model().celsius = celsius;
}

void temperature_sensor_stub_set_read_error(esp_err_t error) noexcept
{
    model().read_error = error;
}

}  // namespace thermo::hal::stub
