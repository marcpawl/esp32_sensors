// Retained data shared across deep-sleep wakes (§5).
//
// Part of the `liblogic` component. The value is trivially copyable so a
// firmware-specific store can place it in retained memory, while `liblogic`
// itself makes no retained-memory or deep-sleep call. Both the firmware and
// the simulator inject a concrete `RtcDataStore` into `Application`.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>
#include <type_traits>

#include "espidfcpp/wifi_types.hpp"

namespace thermo::logic {

// The access point learned on the last successful association. An invalid
// cache means the station must perform a full scan; that is the default so a
// fresh boot behaves exactly as before the cache existed.
struct RtcData {
    espidfcpp::Bssid bssid{};
    std::uint8_t channel = 0;
    bool valid = false;

    friend constexpr bool operator==(RtcData const&, RtcData const&) = default;
};

static_assert(std::is_trivially_copyable_v<RtcData>);

// Storage for the retained cache. The firmware implementation backs this with
// a retained-memory block; the simulator uses the volatile implementation
// below and preserves its contents outside the flash image.
class RtcDataStore {
  public:
    RtcDataStore(RtcDataStore const&) = delete;
    RtcDataStore& operator=(RtcDataStore const&) = delete;
    virtual ~RtcDataStore() = default;

    [[nodiscard]] virtual RtcData load() const noexcept = 0;
    virtual void store(RtcData const& data) noexcept = 0;

  protected:
    RtcDataStore() noexcept = default;
};

// An in-memory store with no retention across process restart. Starts with the
// default invalid cache.
class VolatileRtcDataStore final : public RtcDataStore {
  public:
    [[nodiscard]] RtcData load() const noexcept override { return data_; }

    void store(RtcData const& data) noexcept override { data_ = data; }

  private:
    RtcData data_{};
};

}  // namespace thermo::logic
