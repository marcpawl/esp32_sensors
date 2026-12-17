// Run-mode station connection policy and fallback order (§5).
//
// Part of the `liblogic` component. The decisions depend only on the two
// addressing toggles, the station SSID, whether a cached AP is available, and
// the outcome of the current step, so host tests can cover the whole fallback
// matrix without a radio.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>
#include <optional>

#include "espidfcpp/wifi_types.hpp"
#include "logic/rtc_data.hpp"

namespace thermo::logic {

struct ConnectionSettings {
    bool static_ip_enabled = false;
    bool dhcp_enabled = true;

    friend constexpr bool operator==(ConnectionSettings const&,
                                     ConnectionSettings const&) = default;
};

// A station exists only when an SSID is configured and at least one addressing
// mode is enabled. An empty SSID independently disables the station.
[[nodiscard]] constexpr bool station_should_start(
    bool ssid_present, ConnectionSettings settings) noexcept
{
    return ssid_present &&
           (settings.static_ip_enabled || settings.dhcp_enabled);
}

enum class StationScan : std::uint8_t { kFullScan, kCachedAp };

enum class StationAddressingChoice : std::uint8_t { kDhcp, kStaticIp };

struct StationAttempt {
    bool active = false;
    StationAddressingChoice addressing = StationAddressingChoice::kDhcp;
    StationScan scan = StationScan::kFullScan;

    friend constexpr bool operator==(StationAttempt const&,
                                     StationAttempt const&) = default;
};

enum class ConnectionFailure : std::uint8_t {
    kApNotFound,
    kConnectivity,
};

enum class ConnectionAction : std::uint8_t {
    kFail,
    kRetryFullScan,
    kRetryWithDhcp,
};

enum class OperationFailureAction : std::uint8_t {
    kFail,
    kReconnectWithDhcp,
};

// Returned when a static measurement POST fails and the DHCP fallback will
// retry the POST; the receiver may already have processed the first attempt.
inline constexpr char kDuplicatePostWarning[] =
    "static POST fallback to DHCP retries a measurement that may already have "
    "been received; a duplicate reading is possible";

class ConnectionPolicy {
  public:
    constexpr ConnectionPolicy(ConnectionSettings settings, bool ssid_present,
                               bool cached_ap_valid) noexcept
        : station_enabled_{station_should_start(ssid_present, settings)},
          dhcp_enabled_{settings.dhcp_enabled},
          using_cached_ap_{station_enabled_ && cached_ap_valid},
          addressing_{settings.static_ip_enabled
                          ? StationAddressingChoice::kStaticIp
                          : StationAddressingChoice::kDhcp}
    {
    }

    [[nodiscard]] constexpr bool station_enabled() const noexcept
    {
        return station_enabled_;
    }

    [[nodiscard]] constexpr StationAttempt attempt() const noexcept
    {
        return StationAttempt{
            .active = station_enabled_,
            .addressing = addressing_,
            .scan = using_cached_ap_ ? StationScan::kCachedAp
                                     : StationScan::kFullScan,
        };
    }

    // Handles a failed station connection attempt. One cached-AP retry and one
    // Static-to-DHCP fallback are allowed per wake.
    [[nodiscard]] constexpr ConnectionAction station_failed(
        ConnectionFailure failure) noexcept
    {
        if (!station_enabled_) {
            return ConnectionAction::kFail;
        }
        if (failure == ConnectionFailure::kApNotFound && using_cached_ap_ &&
            !full_scan_retry_used_) {
            using_cached_ap_ = false;
            full_scan_retry_used_ = true;
            return ConnectionAction::kRetryFullScan;
        }
        if (addressing_ == StationAddressingChoice::kStaticIp &&
            dhcp_enabled_ && !dhcp_fallback_used_) {
            return fallback_to_dhcp(ConnectionAction::kRetryWithDhcp);
        }
        return ConnectionAction::kFail;
    }

    // Handles a failed NTP sync or measurement POST. A Static-only wake fails;
    // with DHCP enabled the caller switches the station to DHCP once and
    // retries the failed step.
    [[nodiscard]] constexpr OperationFailureAction operation_failed() noexcept
    {
        if (!station_enabled_ ||
            addressing_ != StationAddressingChoice::kStaticIp ||
            !dhcp_enabled_ || dhcp_fallback_used_) {
            return OperationFailureAction::kFail;
        }
        fallback_to_dhcp(ConnectionAction::kRetryWithDhcp);
        return OperationFailureAction::kReconnectWithDhcp;
    }

  private:
    constexpr ConnectionAction fallback_to_dhcp(
        ConnectionAction action) noexcept
    {
        addressing_ = StationAddressingChoice::kDhcp;
        dhcp_fallback_used_ = true;
        return action;
    }

    bool station_enabled_;
    bool dhcp_enabled_;
    bool using_cached_ap_;
    bool full_scan_retry_used_{false};
    bool dhcp_fallback_used_{false};
    StationAddressingChoice addressing_;
};

// Returns the retained data after a successful association. A missing AP
// report leaves the existing data untouched; a full scan that fails never
// reaches this function, so its cache is not overwritten. The NTP timestamp
// is retained independently of the AP state.
[[nodiscard]] constexpr RtcData learned_ap_update(
    RtcData const& current,
    std::optional<espidfcpp::CachedAp> const& connected) noexcept
{
    if (!connected.has_value() || !connected->valid) {
        return current;
    }
    RtcData learned = current;
    learned.ap = RtcData::Valid{connected->bssid, connected->channel};
    return learned;
}

}  // namespace thermo::logic
