// Observation and control API for the host SNTP fake.
//
// The fake completes a sync synchronously in `esp_sntp_init()` by invoking the
// registered callback, so host tests never wait on a network or a timer.
// `suppress_sync()` models an unreachable server.
#pragma once

#include <cstdint>

namespace thermo::sntp_stub {

struct State {
    bool enabled = false;
    bool sync_suppressed = false;
    std::uint32_t init_calls = 0;
    std::uint32_t stop_calls = 0;
    std::uint32_t sync_epoch = 1780000000;
    char server[64]{};
};

void reset() noexcept;

// Drop the completion callback, as if the server never answered.
void suppress_sync() noexcept;

// Epoch reported by the next successful sync.
void set_sync_epoch(std::uint32_t epoch) noexcept;

[[nodiscard]] State const& state() noexcept;

}  // namespace thermo::sntp_stub
