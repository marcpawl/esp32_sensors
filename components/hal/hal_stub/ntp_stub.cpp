// Software implementation of the ESP-IDF SNTP calls used by
// `espidfcpp::NtpClient` on the linux target.
//
// A real sync completes asynchronously on the SNTP task. The fake completes it
// inside `esp_sntp_init()`, so the wrapper's poll succeeds immediately; tests
// that need a timeout call `suppress_sync()`.
#include "hal_stub/ntp_stub.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_sntp.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>
#include <cstring>

#include <sys/time.h>

namespace thermo::sntp_stub {
namespace {

State& mutable_state() noexcept
{
    static State state{};
    return state;
}

sntp_sync_time_cb_t g_callback = nullptr;

}  // namespace

void reset() noexcept
{
    mutable_state() = State{};
    g_callback = nullptr;
}

void suppress_sync() noexcept
{
    mutable_state().sync_suppressed = true;
}

void set_sync_epoch(std::uint32_t epoch) noexcept
{
    mutable_state().sync_epoch = epoch;
}

State const& state() noexcept
{
    return mutable_state();
}

}  // namespace thermo::sntp_stub

extern "C" void esp_sntp_setoperatingmode(esp_sntp_operatingmode_t) {}

extern "C" void esp_sntp_init(void)
{
    auto& state = thermo::sntp_stub::mutable_state();
    ++state.init_calls;
    state.enabled = true;
    if (thermo::sntp_stub::g_callback == nullptr || state.sync_suppressed) {
        return;
    }
    struct timeval now{};
    now.tv_sec = static_cast<time_t>(state.sync_epoch);
    thermo::sntp_stub::g_callback(&now);
}

extern "C" void esp_sntp_stop(void)
{
    auto& state = thermo::sntp_stub::mutable_state();
    ++state.stop_calls;
    state.enabled = false;
}

extern "C" void esp_sntp_setservername(uint8_t idx, const char* server)
{
    if (idx != 0 || server == nullptr) {
        return;
    }
    auto& state = thermo::sntp_stub::mutable_state();
    std::strncpy(state.server, server, sizeof(state.server) - 1);
    state.server[sizeof(state.server) - 1] = '\0';
}

extern "C" void esp_sntp_set_time_sync_notification_cb(
    sntp_sync_time_cb_t callback)
{
    thermo::sntp_stub::g_callback = callback;
}

extern "C" void esp_sntp_set_sync_interval(uint32_t) {}

extern "C" bool esp_sntp_enabled(void)
{
    return thermo::sntp_stub::mutable_state().enabled;
}
