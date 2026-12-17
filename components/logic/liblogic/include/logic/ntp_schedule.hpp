// When the next NTP sync is due (§3.4).
//
// Part of the `liblogic` component: the decision is pure so it can be tested
// without a clock or a network.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <cstdint>

namespace thermo::logic {

// The last successful sync is reused until it is more than this old.
inline constexpr std::chrono::seconds kMinNtpInterval{23 * 60 * 60};

// True when NTP must run: the timestamp is missing, the clock is behind it
// (a reset or power loss), or it is older than `kMinNtpInterval`.
[[nodiscard]] bool ntp_sync_due(std::uint32_t last_sync_epoch,
                                std::int64_t now_epoch) noexcept;

}  // namespace thermo::logic
