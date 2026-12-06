// Mock of the ESP-IDF SNTP header for the `linux` target.
//
// The real `esp_sntp.h` is part of `lwip`, which is not built for the host.
// `espidfcpp::NtpClient` keeps the ESP-IDF include spelling, so this mirror
// declares the subset it uses and `ntp_stub.cpp` implements it. On the chip the
// real header and lwip provide both.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <sys/time.h>

#ifdef __cplusplus
extern "C" {
#endif

// NOLINTBEGIN

typedef enum {
    ESP_SNTP_OPMODE_POLL = 0,
    ESP_SNTP_OPMODE_LISTENONLY,
} esp_sntp_operatingmode_t;

// Called when a time exchange completes; `tv` holds the server time.
typedef void (*sntp_sync_time_cb_t)(struct timeval* tv);

void esp_sntp_setoperatingmode(esp_sntp_operatingmode_t operating_mode);
void esp_sntp_init(void);
void esp_sntp_stop(void);
void esp_sntp_setservername(uint8_t idx, const char* server);
void esp_sntp_set_time_sync_notification_cb(sntp_sync_time_cb_t callback);
void esp_sntp_set_sync_interval(uint32_t interval_ms);
bool esp_sntp_enabled(void);

// NOLINTEND

#ifdef __cplusplus
}
#endif
