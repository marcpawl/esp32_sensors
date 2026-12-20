// The connectivity test's result snapshot (§5.1.1, §6).
//
// Part of the `liblogic` component: the test job writes the three stage
// results through `OperationalDataLock`, and the page, the JSON endpoint, and
// later RUN mode read one consistent snapshot. RAM-only: a reboot or a
// deep-sleep wake starts again from the default (all `untested`).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>
#include <string_view>
#include <type_traits>

#include "espidfcpp/wifi_types.hpp"
#include "logic/firmware_version.hpp"
#include "utility/sequence_lock.hpp"
#include "utility/static_string.hpp"

namespace thermo::logic {

// Lifecycle of the current or last run.
enum class TestPhase : std::uint8_t { idle = 0, running, complete };

// One stage of the run.
enum class TestState : std::uint8_t {
    untested = 0,
    running,
    success,
    failure,
};

struct StationTestResult {
    TestState state = TestState::untested;
    espidfcpp::Ipv4AddressText ip{};
    std::int8_t received_signal_strength_indicator = 0;
    std::uint8_t disconnect_reason = 0;
};

struct NtpTestResult {
    TestState state = TestState::untested;
    std::uint32_t epoch = 0;
};

// Why the destination stage failed. `none` means the stage did not fail, so a
// successful or still-running stage carries `none`.
enum class DestinationFailure : std::uint8_t {
    none = 0,
    not_configured,
    connectivity,
    api,
};

struct DestinationTestResult {
    TestState state = TestState::untested;
    DestinationFailure failure = DestinationFailure::none;
    std::uint16_t http_status = 0;
    // The exact stable release tag the receiver reported, empty when none was
    // reported. `update_available` is true only when that tag is strictly
    // newer than the running firmware.
    utility::static_string<kMaxReleaseTagLength> latest_tag{};
    bool update_available = false;
};

// Human-readable text for the ESP-IDF `WIFI_REASON_*` code the station
// reported. The numeric code stays in the JSON as well for support.
[[nodiscard]] constexpr std::string_view station_reason_text(
    std::uint8_t reason) noexcept
{
    switch (reason) {
        case 0:
            return {};  // No disconnect.
        case 8:
            return "disconnected by request";
        case 15:
            return "WPA handshake timed out";
        case 200:
            return "beacon timeout";
        case 201:
            return "AP not found";
        case 202:
            return "authentication failed (check the password)";
        case 203:
            return "association failed";
        case 204:
            return "WPA handshake timed out";
        case 205:
            return "connection failed";
        default:
            return "WiFi error";
    }
}

// One run's results. A new run resets every stage in the same write that
// bumps `run`, so a reader never sees results from two runs.
//
// `completed_at_ms` is a monotonic millisecond count (`kNeverCompletedMs`
// until `finish_run()`), not a wall-clock time: the snapshot is only valid
// within the current power cycle.
struct OperationalData {
    static constexpr std::uint32_t kNeverCompletedMs = 0xFFFFFFFFU;

    std::uint32_t run = 0;
    TestPhase phase = TestPhase::idle;
    StationTestResult station{};
    NtpTestResult ntp{};
    DestinationTestResult destination{};
    std::uint32_t completed_at_ms = kNeverCompletedMs;

    // Starts the next run: every stage resets to `untested`, the counter
    // advances, and the completion timestamp clears.
    constexpr void start_run() noexcept;

    // Records the monotonic completion time. The job calls this after the
    // last stage, whether it succeeded or not.
    constexpr void finish_run(std::uint32_t now_ms) noexcept;

    // True only when the latest run completed with all three stages
    // successful. Live link state is not part of this decision; RUN mode must
    // combine it with the `WifiRadio` snapshot.
    [[nodiscard]] constexpr bool is_upload_ready() const noexcept;
};

// The test job and the page endpoint share one snapshot. Every writer must
// use `overwrite()`, which re-reads and retries after a concurrent update.
// `write()` rejects a stale snapshot, and a caller using it would have to
// merge every field another writer touched, including fields added later.
using OperationalDataLock =
    SequenceLock<OperationalData, ConcurrentWriters::Enabled>;

constexpr void OperationalData::start_run() noexcept
{
    // Reset through a whole-model assignment, so a field added to
    // `OperationalData` later is cleared without a merge list to update.
    const std::uint32_t next_run = run + 1;
    *this = OperationalData{};
    run = next_run;
    phase = TestPhase::running;
}

constexpr void OperationalData::finish_run(std::uint32_t now_ms) noexcept
{
    phase = TestPhase::complete;
    completed_at_ms = now_ms;
}

constexpr bool OperationalData::is_upload_ready() const noexcept
{
    return phase == TestPhase::complete &&
           station.state == TestState::success &&
           ntp.state == TestState::success &&
           destination.state == TestState::success;
}

static_assert(std::is_trivially_copyable_v<OperationalData>,
              "SequenceLock requires a trivially copyable model");

}  // namespace thermo::logic
