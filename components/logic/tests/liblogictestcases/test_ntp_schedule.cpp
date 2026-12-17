// Tests for the retained NTP cadence decision (§3.4).
#include "logic/ntp_schedule.hpp"
#include "unity.h"

#include <chrono>
#include <cstdint>

using thermo::logic::kMinNtpInterval;
using thermo::logic::ntp_sync_due;

namespace {

constexpr std::int64_t kNow = 1797000000;

std::int64_t hours(std::int64_t count)
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::hours{count})
        .count();
}

}  // namespace

TEST_CASE("ntp schedule: a missing timestamp is due", "[ntp_schedule]")
{
    TEST_ASSERT_TRUE(ntp_sync_due(0, kNow));
}

TEST_CASE("ntp schedule: a clock behind the timestamp is due", "[ntp_schedule]")
{
    TEST_ASSERT_TRUE(ntp_sync_due(static_cast<std::uint32_t>(kNow + 1), kNow));
}

TEST_CASE("ntp schedule: the same timestamp is not due", "[ntp_schedule]")
{
    TEST_ASSERT_FALSE(ntp_sync_due(static_cast<std::uint32_t>(kNow), kNow));
}

TEST_CASE("ntp schedule: the 23-hour boundary is not due", "[ntp_schedule]")
{
    const auto last = kNow - kMinNtpInterval.count();
    TEST_ASSERT_FALSE(ntp_sync_due(static_cast<std::uint32_t>(last), kNow));
}

TEST_CASE("ntp schedule: over 23 hours is due", "[ntp_schedule]")
{
    const auto last = kNow - kMinNtpInterval.count() - 1;
    TEST_ASSERT_TRUE(ntp_sync_due(static_cast<std::uint32_t>(last), kNow));
    TEST_ASSERT_TRUE(
        ntp_sync_due(static_cast<std::uint32_t>(kNow - hours(48)), kNow));
}

TEST_CASE("ntp schedule: a 64-bit now epoch is compared without truncation",
          "[ntp_schedule]")
{
    constexpr std::int64_t kFarFuture = static_cast<std::int64_t>(1) << 40;
    TEST_ASSERT_TRUE(ntp_sync_due(1, kFarFuture));
}
