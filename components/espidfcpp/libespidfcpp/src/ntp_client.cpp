// NTP client implementation over ESP-IDF's SNTP service.
#include "espidfcpp/ntp_client.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_log.h"
#include "esp_sntp.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>

#include <sys/time.h>

#include "espidfcpp/task.hpp"

namespace thermo::espidfcpp {
namespace {

constexpr char const* kTag = "ntp_client";

// A DNS name is at most 253 characters; leave room for the NUL.
constexpr std::size_t kMaxHostLength = 253;

std::atomic<bool> g_synced{false};
std::atomic<std::uint32_t> g_epoch{0};

void on_sync(struct timeval* time) noexcept
{
    if (time != nullptr && time->tv_sec > 0) {
        g_epoch.store(static_cast<std::uint32_t>(time->tv_sec),
                      std::memory_order_release);
    }
    g_synced.store(true, std::memory_order_release);
}

}  // namespace

std::expected<std::uint32_t, esp_err_t> NtpClient::sync(
    std::string_view host, std::chrono::milliseconds timeout) noexcept
{
    if (host.empty() || host.size() > kMaxHostLength) {
        return std::unexpected(ESP_ERR_INVALID_ARG);
    }

    char server[kMaxHostLength + 1]{};
    std::memcpy(server, host.data(), host.size());

    // A run may follow an earlier one; never inherit its sync.
    if (esp_sntp_enabled()) {
        esp_sntp_stop();
    }
    g_synced.store(false, std::memory_order_release);
    g_epoch.store(0, std::memory_order_release);

    esp_sntp_set_time_sync_notification_cb(&on_sync);
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, server);
    esp_sntp_init();

    constexpr auto kPollInterval = std::chrono::milliseconds{50};
    std::chrono::steady_clock::time_point const deadline =
        std::chrono::steady_clock::now() + timeout;
    while (!g_synced.load(std::memory_order_acquire)) {
        if (std::chrono::steady_clock::now() >= deadline) {
            esp_sntp_stop();
            ESP_LOGW(kTag, "SNTP sync from '%s' timed out", server);
            return std::unexpected(ESP_ERR_TIMEOUT);
        }
        vTaskDelay(kPollInterval);
    }

    std::uint32_t const epoch = g_epoch.load(std::memory_order_acquire);
    esp_sntp_stop();
    if (epoch == 0) {
        return std::unexpected(ESP_FAIL);
    }
    return epoch;
}

}  // namespace thermo::espidfcpp
