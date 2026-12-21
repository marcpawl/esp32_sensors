// Tests for the host HTTPS OTA stub (`esp_https_ota.h` and `esp_ota_ops.h` on
// the linux target).
//
// The stub keeps the host application linkable where ESP-IDF's OTA components
// are empty. These cases pin its contract: default failure, scripted results,
// URL recording, argument validation, call counting, and reset.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_ota_ops.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include "hal_stub/ota_stub.hpp"
#include "unity.h"

namespace {

using thermo::ota_stub::reset;
using thermo::ota_stub::set_apply_result;
using thermo::ota_stub::set_mark_valid_result;
using thermo::ota_stub::state;

char const* const kUrl =
    "https://github.com/marcpawl/esp32_sensors/releases/download/"
    "v0.1-20261220/mcgowan.bin";
char const* const kOtherUrl =
    "https://github.com/marcpawl/esp32_sensors/releases/download/"
    "v0.1-20261221/mcgowan.bin";

esp_https_ota_config_t ota_config(esp_http_client_config_t& http)
{
    esp_https_ota_config_t config{};
    config.http_config = &http;
    return config;
}

}  // namespace

TEST_CASE("ota_stub: defaults fail apply and confirm the running image",
          "[ota_stub]")
{
    reset();
    TEST_ASSERT_EQUAL(ESP_FAIL, state().apply_result);
    TEST_ASSERT_EQUAL(ESP_OK, state().mark_valid_result);
    TEST_ASSERT_EQUAL_UINT32(0, state().apply_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state().mark_valid_calls);
    TEST_ASSERT_TRUE(state().url.empty());

    esp_http_client_config_t http{};
    http.url = kUrl;
    esp_https_ota_config_t config = ota_config(http);

    TEST_ASSERT_EQUAL(ESP_FAIL, esp_https_ota(&config));
    TEST_ASSERT_EQUAL_UINT32(1, state().apply_calls);
    TEST_ASSERT_EQUAL_STRING(kUrl, state().url.c_str());

    TEST_ASSERT_EQUAL(ESP_OK, esp_ota_mark_app_valid_cancel_rollback());
    TEST_ASSERT_EQUAL_UINT32(1, state().mark_valid_calls);
    reset();
}

TEST_CASE("ota_stub: scripted results are returned and the latest URL is kept",
          "[ota_stub]")
{
    reset();
    set_apply_result(ESP_OK);
    set_mark_valid_result(ESP_ERR_INVALID_STATE);

    esp_http_client_config_t first_http{};
    first_http.url = kUrl;
    esp_https_ota_config_t first_config = ota_config(first_http);
    esp_http_client_config_t second_http{};
    second_http.url = kOtherUrl;
    esp_https_ota_config_t second_config = ota_config(second_http);

    TEST_ASSERT_EQUAL(ESP_OK, esp_https_ota(&first_config));
    TEST_ASSERT_EQUAL(ESP_OK, esp_https_ota(&second_config));
    TEST_ASSERT_EQUAL_UINT32(2, state().apply_calls);
    TEST_ASSERT_EQUAL_STRING(kOtherUrl, state().url.c_str());

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      esp_ota_mark_app_valid_cancel_rollback());
    TEST_ASSERT_EQUAL_UINT32(1, state().mark_valid_calls);
    reset();
}

TEST_CASE("ota_stub: invalid configurations are rejected without recording",
          "[ota_stub]")
{
    reset();
    set_apply_result(ESP_OK);

    esp_http_client_config_t http{};
    http.url = kUrl;
    esp_https_ota_config_t config = ota_config(http);

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_https_ota(nullptr));
    config.http_config = nullptr;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_https_ota(&config));

    config.http_config = &http;
    http.url = nullptr;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_https_ota(&config));

    http.url = "";
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, esp_https_ota(&config));

    TEST_ASSERT_EQUAL_UINT32(4, state().apply_calls);
    TEST_ASSERT_TRUE(state().url.empty());
    TEST_ASSERT_EQUAL(ESP_OK, state().apply_result);
    reset();
}

TEST_CASE("ota_stub: reset clears the URL, counters, and scripted results",
          "[ota_stub]")
{
    reset();
    set_apply_result(ESP_OK);
    set_mark_valid_result(ESP_ERR_TIMEOUT);
    esp_http_client_config_t http{};
    http.url = kUrl;
    esp_https_ota_config_t config = ota_config(http);
    TEST_ASSERT_EQUAL(ESP_OK, esp_https_ota(&config));
    TEST_ASSERT_EQUAL(ESP_ERR_TIMEOUT,
                      esp_ota_mark_app_valid_cancel_rollback());

    reset();

    TEST_ASSERT_EQUAL(ESP_FAIL, state().apply_result);
    TEST_ASSERT_EQUAL(ESP_OK, state().mark_valid_result);
    TEST_ASSERT_EQUAL_UINT32(0, state().apply_calls);
    TEST_ASSERT_EQUAL_UINT32(0, state().mark_valid_calls);
    TEST_ASSERT_TRUE(state().url.empty());
}
