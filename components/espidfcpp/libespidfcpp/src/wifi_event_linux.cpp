// Definition of the `WIFI_EVENT` event base for the linux target.
//
// On the chip, ESP-IDF's esp_wifi component defines it. On linux that component
// is empty, so `hal_stub`'s mirrored esp_wifi.h declares it and exactly one
// source must define it. It lives here rather than in a HAL backend because a
// project can link both `hal_stub` and `hal_hwsim`, which would duplicate the
// symbol.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_wifi.h"
#pragma GCC diagnostic pop
// NOLINTEND

extern "C" {
ESP_EVENT_DEFINE_BASE(WIFI_EVENT);
}
