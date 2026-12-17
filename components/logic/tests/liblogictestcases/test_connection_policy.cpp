// Host tests for the run-mode station connection policy (§5).
#include "logic/connection_policy.hpp"

#include <optional>
#include <string_view>
#include <variant>

#include "unity.h"

namespace {

using thermo::espidfcpp::CachedAp;
using thermo::logic::ConnectionAction;
using thermo::logic::ConnectionFailure;
using thermo::logic::ConnectionPolicy;
using thermo::logic::ConnectionSettings;
using thermo::logic::learned_ap_update;
using thermo::logic::OperationFailureAction;
using thermo::logic::RtcData;
using thermo::logic::station_should_start;
using thermo::logic::StationAddressingChoice;
using thermo::logic::StationAttempt;
using thermo::logic::StationScan;

constexpr ConnectionSettings kStaticOnly{
    .static_ip_enabled = true,
    .dhcp_enabled = false,
};
constexpr ConnectionSettings kDhcpOnly{
    .static_ip_enabled = false,
    .dhcp_enabled = true,
};
constexpr ConnectionSettings kStaticThenDhcp{
    .static_ip_enabled = true,
    .dhcp_enabled = true,
};
constexpr ConnectionSettings kBothOff{
    .static_ip_enabled = false,
    .dhcp_enabled = false,
};

StationAttempt expect_attempt(ConnectionPolicy const& policy, bool active,
                              StationAddressingChoice addressing,
                              StationScan scan)
{
    const StationAttempt attempt = policy.attempt();
    TEST_ASSERT_EQUAL(active, attempt.active);
    TEST_ASSERT_TRUE(addressing == attempt.addressing);
    TEST_ASSERT_TRUE(scan == attempt.scan);
    return attempt;
}

}  // namespace

TEST_CASE("connection policy: both toggles off disables the station",
          "[connection_policy]")
{
    TEST_ASSERT_FALSE(station_should_start(true, kBothOff));
    ConnectionPolicy policy{kBothOff, true, true};
    TEST_ASSERT_FALSE(policy.station_enabled());
    expect_attempt(policy, false, StationAddressingChoice::kDhcp,
                   StationScan::kFullScan);
    TEST_ASSERT_TRUE(policy.station_failed(ConnectionFailure::kConnectivity) ==
                     ConnectionAction::kFail);
    TEST_ASSERT_TRUE(policy.operation_failed() ==
                     OperationFailureAction::kFail);
}

TEST_CASE("connection policy: an empty station SSID disables the station",
          "[connection_policy]")
{
    TEST_ASSERT_FALSE(station_should_start(false, kStaticThenDhcp));
    ConnectionPolicy policy{kStaticThenDhcp, false, true};
    TEST_ASSERT_FALSE(policy.station_enabled());
    expect_attempt(policy, false, StationAddressingChoice::kStaticIp,
                   StationScan::kFullScan);
}

TEST_CASE("connection policy: static then DHCP tries static first",
          "[connection_policy]")
{
    ConnectionPolicy policy{kStaticThenDhcp, true, false};
    expect_attempt(policy, true, StationAddressingChoice::kStaticIp,
                   StationScan::kFullScan);

    TEST_ASSERT_TRUE(policy.station_failed(ConnectionFailure::kConnectivity) ==
                     ConnectionAction::kRetryWithDhcp);
    expect_attempt(policy, true, StationAddressingChoice::kDhcp,
                   StationScan::kFullScan);

    // One fallback per wake.
    TEST_ASSERT_TRUE(policy.station_failed(ConnectionFailure::kConnectivity) ==
                     ConnectionAction::kFail);
}

TEST_CASE("connection policy: static-only failure fails the wake",
          "[connection_policy]")
{
    ConnectionPolicy policy{kStaticOnly, true, false};
    expect_attempt(policy, true, StationAddressingChoice::kStaticIp,
                   StationScan::kFullScan);
    TEST_ASSERT_TRUE(policy.station_failed(ConnectionFailure::kConnectivity) ==
                     ConnectionAction::kFail);
    expect_attempt(policy, true, StationAddressingChoice::kStaticIp,
                   StationScan::kFullScan);
    TEST_ASSERT_TRUE(policy.operation_failed() ==
                     OperationFailureAction::kFail);
}

TEST_CASE("connection policy: DHCP-only failure fails the wake",
          "[connection_policy]")
{
    ConnectionPolicy policy{kDhcpOnly, true, false};
    expect_attempt(policy, true, StationAddressingChoice::kDhcp,
                   StationScan::kFullScan);
    TEST_ASSERT_TRUE(policy.station_failed(ConnectionFailure::kConnectivity) ==
                     ConnectionAction::kFail);
    TEST_ASSERT_TRUE(policy.operation_failed() ==
                     OperationFailureAction::kFail);
}

TEST_CASE("connection policy: cached AP is tried before a full scan",
          "[connection_policy]")
{
    ConnectionPolicy policy{kDhcpOnly, true, true};
    expect_attempt(policy, true, StationAddressingChoice::kDhcp,
                   StationScan::kCachedAp);

    TEST_ASSERT_TRUE(policy.station_failed(ConnectionFailure::kApNotFound) ==
                     ConnectionAction::kRetryFullScan);
    expect_attempt(policy, true, StationAddressingChoice::kDhcp,
                   StationScan::kFullScan);

    // A single full-scan retry; it does not loop back to the cache.
    TEST_ASSERT_TRUE(policy.station_failed(ConnectionFailure::kApNotFound) ==
                     ConnectionAction::kFail);
}

TEST_CASE("connection policy: fallback order is cached, full scan, then DHCP",
          "[connection_policy]")
{
    ConnectionPolicy policy{kStaticThenDhcp, true, true};
    expect_attempt(policy, true, StationAddressingChoice::kStaticIp,
                   StationScan::kCachedAp);

    TEST_ASSERT_TRUE(policy.station_failed(ConnectionFailure::kApNotFound) ==
                     ConnectionAction::kRetryFullScan);
    expect_attempt(policy, true, StationAddressingChoice::kStaticIp,
                   StationScan::kFullScan);

    TEST_ASSERT_TRUE(policy.station_failed(ConnectionFailure::kConnectivity) ==
                     ConnectionAction::kRetryWithDhcp);
    expect_attempt(policy, true, StationAddressingChoice::kDhcp,
                   StationScan::kFullScan);

    TEST_ASSERT_TRUE(policy.station_failed(ConnectionFailure::kConnectivity) ==
                     ConnectionAction::kFail);
}

TEST_CASE("connection policy: a non-AP failure does not rescan the cache",
          "[connection_policy]")
{
    ConnectionPolicy policy{kDhcpOnly, true, true};
    expect_attempt(policy, true, StationAddressingChoice::kDhcp,
                   StationScan::kCachedAp);
    TEST_ASSERT_TRUE(policy.station_failed(ConnectionFailure::kConnectivity) ==
                     ConnectionAction::kFail);
}

TEST_CASE("connection policy: static NTP or POST failure reconnects with DHCP",
          "[connection_policy]")
{
    ConnectionPolicy ntp_policy{kStaticThenDhcp, true, false};
    TEST_ASSERT_TRUE(ntp_policy.operation_failed() ==
                     OperationFailureAction::kReconnectWithDhcp);
    expect_attempt(ntp_policy, true, StationAddressingChoice::kDhcp,
                   StationScan::kFullScan);
    TEST_ASSERT_TRUE(ntp_policy.operation_failed() ==
                     OperationFailureAction::kFail);

    ConnectionPolicy post_policy{kStaticThenDhcp, true, false};
    TEST_ASSERT_TRUE(post_policy.operation_failed() ==
                     OperationFailureAction::kReconnectWithDhcp);
    expect_attempt(post_policy, true, StationAddressingChoice::kDhcp,
                   StationScan::kFullScan);
    TEST_ASSERT_TRUE(post_policy.operation_failed() ==
                     OperationFailureAction::kFail);
}

TEST_CASE("connection policy: static-only operation failure does not fall back",
          "[connection_policy]")
{
    ConnectionPolicy policy{kStaticOnly, true, false};
    TEST_ASSERT_TRUE(policy.operation_failed() ==
                     OperationFailureAction::kFail);
    expect_attempt(policy, true, StationAddressingChoice::kStaticIp,
                   StationScan::kFullScan);
}

TEST_CASE("connection policy: a successful association re-learns the AP",
          "[connection_policy]")
{
    RtcData old;
    old.ap = RtcData::Valid{{0x10, 0x20, 0x30, 0x40, 0x50, 0x60}, 1};
    old.ntp_time = 1780000000U;
    CachedAp connected;
    connected.bssid = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    connected.channel = 6;
    connected.valid = true;

    const RtcData updated = learned_ap_update(old, connected);
    auto const* ap = std::get_if<RtcData::Valid>(&updated.ap);
    TEST_ASSERT_NOT_NULL(ap);
    TEST_ASSERT_EQUAL_UINT8(6, ap->channel);
    TEST_ASSERT_EQUAL_UINT8(0xAA, ap->bssid[0]);
    TEST_ASSERT_EQUAL_UINT8(0xFF, ap->bssid[5]);
    TEST_ASSERT_EQUAL_UINT32(1780000000U, updated.ntp_time);
}

TEST_CASE("connection policy: failed scan leaves the learned AP untouched",
          "[connection_policy]")
{
    RtcData old;
    old.ap = RtcData::NotValid{};
    old.ntp_time = 42U;

    const RtcData unchanged = learned_ap_update(old, std::nullopt);
    TEST_ASSERT_TRUE(unchanged == old);
}

TEST_CASE("connection policy: POST fallback warns about duplicate readings",
          "[connection_policy]")
{
    const std::string_view warning = thermo::logic::kDuplicatePostWarning;
    TEST_ASSERT_TRUE(warning.find("duplicate") != std::string_view::npos);
    TEST_ASSERT_TRUE(warning.find("POST") != std::string_view::npos);
}
