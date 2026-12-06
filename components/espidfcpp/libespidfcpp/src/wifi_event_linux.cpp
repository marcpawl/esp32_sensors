// Definitions of the event bases the WiFi wrapper registers for on linux.
//
// On the chip, ESP-IDF's esp_wifi and esp_netif components define them. On
// linux the WiFi driver is empty and the stub netif replaces the loopback
// object, so the wrapper must provide exactly one definition. They live here
// rather than in a HAL backend because a project can link both `hal_stub` and
// `hal_hwsim`, which would duplicate the symbols.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#pragma GCC diagnostic pop
// NOLINTEND

extern "C" {
ESP_EVENT_DEFINE_BASE(WIFI_EVENT);
ESP_EVENT_DEFINE_BASE(IP_EVENT);
}
