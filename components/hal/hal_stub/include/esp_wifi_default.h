// Mock of ESP-IDF's default WiFi netif header for the linux target.
//
// The real `esp_wifi` component is empty there; these declarations keep the
// ESP-IDF include spelling in the wrapper source. The software implementation
// lives in `wifi_driver_stub.cpp`.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_netif.h"
#pragma GCC diagnostic pop
// NOLINTEND

#ifdef __cplusplus
extern "C" {
#endif

// NOLINTBEGIN

esp_netif_t* esp_netif_create_default_wifi_ap(void);
esp_netif_t* esp_netif_create_default_wifi_sta(void);
// The real declaration is `void*`, not `esp_netif_t*`, so the mirror keeps
// the same signature.
void esp_netif_destroy_default_wifi(void* esp_netif);

// NOLINTEND

#ifdef __cplusplus
}
#endif
