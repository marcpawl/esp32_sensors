// Mock of the ESP-IDF temperature-sensor driver header for the linux target.
//
// The declarations mirror the real driver so sources keep the ESP-IDF include
// spelling. The entry points this repository uses are implemented in
// `temperature_sensor_stub.cpp`; the interrupt API is omitted until a host
// test needs it.
//
// The real header cannot be used here: it includes
// `hal/temperature_sensor_types.h`, which pulls SoC-only headers that do not
// build for `linux`.
#pragma once

#include <stdint.h>

// NOLINTBEGIN
#include "esp_err.h"
// NOLINTEND

#ifdef __cplusplus
extern "C" {
#endif

// The whole file is considered 3rd party.
// NOLINTBEGIN

typedef enum {
    TEMPERATURE_SENSOR_CLK_SRC_DEFAULT = 0,
} temperature_sensor_clk_src_t;

typedef struct temperature_sensor_obj_t* temperature_sensor_handle_t;

typedef struct {
    int range_min;
    int range_max;
    temperature_sensor_clk_src_t clk_src;

    struct {
        uint32_t allow_pd;
    } flags;
} temperature_sensor_config_t;

#define TEMPERATURE_SENSOR_CONFIG_DEFAULT(min, max)    \
    {                                                  \
        .range_min = min,                              \
        .range_max = max,                              \
        .clk_src = TEMPERATURE_SENSOR_CLK_SRC_DEFAULT, \
        .flags =                                       \
            {                                          \
                .allow_pd = 0,                         \
            },                                         \
    }

esp_err_t temperature_sensor_install(
    const temperature_sensor_config_t* tsens_config,
    temperature_sensor_handle_t* ret_tsens);

esp_err_t temperature_sensor_uninstall(temperature_sensor_handle_t tsens);

esp_err_t temperature_sensor_enable(temperature_sensor_handle_t tsens);

esp_err_t temperature_sensor_disable(temperature_sensor_handle_t tsens);

esp_err_t temperature_sensor_get_celsius(temperature_sensor_handle_t tsens,
                                         float* out_celsius);

// NOLINTEND

#ifdef __cplusplus
}
#endif
