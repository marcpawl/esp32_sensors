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
#include <variant>

#include "espidfcpp/wifi_types.hpp"

namespace thermo::logic {

// Everything retained across deep sleep. The access point learned on the last
// successful association is a three-state variant: nothing has ever been
// stored, a record exists but its AP fields are not usable, or the AP fields
// are valid. The last successful NTP sync is independent of that state; zero
// means it has never been stored.
struct RtcData {
    struct NotStored {
        friend constexpr bool operator==(NotStored const&,
                                         NotStored const&) = default;
    };

    struct NotValid {
        friend constexpr bool operator==(NotValid const&,
                                         NotValid const&) = default;
    };

    struct Valid {
        espidfcpp::Bssid bssid{};
        std::uint8_t channel = 0;

        friend constexpr bool operator==(Valid const&, Valid const&) = default;
    };

    using ApCache = std::variant<NotStored, NotValid, Valid>;

    ApCache ap{};
    std::uint32_t ntp_time = 0;

    friend constexpr bool operator==(RtcData const&, RtcData const&) = default;
};

static_assert(std::is_trivially_copyable_v<RtcData>);

// Storage for the retained data. The firmware implementation backs this with
// a retained-memory block; the simulator supplies a volatile implementation
// and preserves its contents outside the flash image.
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

}  // namespace thermo::logic
