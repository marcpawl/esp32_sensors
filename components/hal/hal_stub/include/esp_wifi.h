// Mock of the ESP-IDF WiFi driver header for the linux target.
//
// The declarations mirror the subset of the real driver used by
// `espidfcpp::WifiRadio`, so sources keep the ESP-IDF include spelling. The
// functions are implemented in `wifi_driver_stub.cpp`.
#pragma once

#include <stdint.h>

// NOLINTBEGIN
#include "esp_err.h"
#include "esp_event.h"
// NOLINTEND

#ifdef __cplusplus
extern "C" {
#endif

// NOLINTBEGIN

#define ESP_ERR_WIFI_BASE 0x3000
#define ESP_ERR_WIFI_NOT_INIT (ESP_ERR_WIFI_BASE + 1)
#define ESP_ERR_WIFI_NOT_STARTED (ESP_ERR_WIFI_BASE + 2)
#define ESP_ERR_WIFI_NOT_STOPPED (ESP_ERR_WIFI_BASE + 3)
#define ESP_ERR_WIFI_NOT_CONNECT (ESP_ERR_WIFI_BASE + 15)

// The driver's reason code for a deliberate `esp_wifi_disconnect()`.
#define WIFI_REASON_ASSOC_LEAVE 8
// The station could not find the requested access point.
#define WIFI_REASON_NO_AP_FOUND 201

typedef enum {
    WIFI_MODE_NULL = 0,
    WIFI_MODE_STA,
    WIFI_MODE_AP,
    WIFI_MODE_APSTA,
    WIFI_MODE_MAX,
} wifi_mode_t;

typedef enum {
    WIFI_IF_STA = 0,
    WIFI_IF_AP,
    WIFI_IF_MAX,
} wifi_interface_t;

typedef enum {
    WIFI_AUTH_OPEN = 0,
    WIFI_AUTH_WEP,
    WIFI_AUTH_WPA_PSK,
    WIFI_AUTH_WPA2_PSK,
    WIFI_AUTH_WPA_WPA2_PSK,
    WIFI_AUTH_MAX,
} wifi_auth_mode_t;

typedef enum {
    WIFI_STORAGE_FLASH = 0,
    WIFI_STORAGE_RAM,
    WIFI_STORAGE_MAX,
} wifi_storage_t;

// The subset of `wifi_event_t` the wrapper handles. The real enum has more
// members; the stub keeps only the ones that drive readiness.
typedef enum {
    WIFI_EVENT_AP_START = 0,
    WIFI_EVENT_AP_STOP,
    WIFI_EVENT_STA_START,
    WIFI_EVENT_STA_CONNECTED,
    WIFI_EVENT_STA_DISCONNECTED,
} wifi_event_t;

ESP_EVENT_DECLARE_BASE(WIFI_EVENT);

typedef struct {
    uint8_t ssid[32];
    uint8_t password[64];
    uint8_t ssid_len;
    uint8_t channel;
    wifi_auth_mode_t authmode;
    uint8_t ssid_hidden;
    uint8_t max_connection;
} wifi_ap_config_t;

typedef struct {
    uint8_t ssid[32];
    uint8_t password[64];
    uint8_t bssid_set;
    uint8_t bssid[6];
    uint8_t channel;
} wifi_sta_config_t;

typedef union {
    wifi_ap_config_t ap;
    wifi_sta_config_t sta;
} wifi_config_t;

// The subset of the driver's station records the wrapper reads. The real
// structures have many more fields; only the ones the wrapper inspects are
// mirrored here.
typedef struct {
    uint8_t bssid[6];
    uint8_t primary;
    int8_t rssi;
} wifi_ap_record_t;

typedef struct {
    uint8_t reason;
} wifi_event_sta_disconnected_t;

typedef struct {
    uint32_t magic;
} wifi_init_config_t;

#define WIFI_INIT_CONFIG_DEFAULT() {0}

esp_err_t esp_wifi_init(const wifi_init_config_t* config);
esp_err_t esp_wifi_set_storage(wifi_storage_t storage);
esp_err_t esp_wifi_deinit(void);
esp_err_t esp_wifi_stop(void);
esp_err_t esp_wifi_set_mode(wifi_mode_t mode);
esp_err_t esp_wifi_start(void);
esp_err_t esp_wifi_set_config(wifi_interface_t interface, wifi_config_t* conf);
esp_err_t esp_wifi_disconnect(void);
esp_err_t esp_wifi_connect(void);
esp_err_t esp_wifi_sta_get_ap_info(wifi_ap_record_t* ap_info);

// NOLINTEND

#ifdef __cplusplus
}
#endif
