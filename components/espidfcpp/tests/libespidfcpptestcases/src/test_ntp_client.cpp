// Host tests for `espidfcpp::NtpClient`.
//
// The SNTP calls come from the `hal_stub` fake, which completes a sync inside
// `esp_sntp_init()`. That makes the success path deterministic and lets the
// suppression flag model an unreachable server without waiting.
#include "espidfcpp/ntp_client.hpp"

#include <chrono>
#include <string>

#include "hal_stub/ntp_stub.hpp"
#include "unity.h"

namespace {

using thermo::espidfcpp::NtpClient;

}  // namespace

TEST_CASE("ntp client: a completed sync returns the server epoch",
          "[ntp_client]")
{
    thermo::sntp_stub::reset();
    NtpClient client;

    const auto result =
        client.sync("time.example", std::chrono::milliseconds{100});
    TEST_ASSERT_TRUE(result.has_value());
    TEST_ASSERT_EQUAL_UINT32(thermo::sntp_stub::state().sync_epoch, *result);
    TEST_ASSERT_EQUAL_STRING("time.example", thermo::sntp_stub::state().server);
    TEST_ASSERT_FALSE(thermo::sntp_stub::state().enabled);
    TEST_ASSERT_EQUAL_UINT32(1, thermo::sntp_stub::state().init_calls);
    TEST_ASSERT_EQUAL_UINT32(1, thermo::sntp_stub::state().stop_calls);
}

TEST_CASE("ntp client: no exchange is a timeout, not an old clock",
          "[ntp_client]")
{
    thermo::sntp_stub::reset();
    thermo::sntp_stub::suppress_sync();
    NtpClient client;

    const auto result =
        client.sync("time.example", std::chrono::milliseconds{0});
    TEST_ASSERT_FALSE(result.has_value());
    TEST_ASSERT_EQUAL(ESP_ERR_TIMEOUT, result.error());
    // The server was still attempted and SNTP was stopped again.
    TEST_ASSERT_EQUAL_UINT32(1, thermo::sntp_stub::state().init_calls);
    TEST_ASSERT_EQUAL_UINT32(1, thermo::sntp_stub::state().stop_calls);
    TEST_ASSERT_FALSE(thermo::sntp_stub::state().enabled);
}

TEST_CASE("ntp client: an unusable host never starts SNTP", "[ntp_client]")
{
    thermo::sntp_stub::reset();
    NtpClient client;

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      client.sync("", std::chrono::milliseconds{0}).error());
    const std::string oversized(254, 'h');
    TEST_ASSERT_EQUAL(
        ESP_ERR_INVALID_ARG,
        client.sync(oversized, std::chrono::milliseconds{0}).error());
    TEST_ASSERT_EQUAL_UINT32(0, thermo::sntp_stub::state().init_calls);
}
