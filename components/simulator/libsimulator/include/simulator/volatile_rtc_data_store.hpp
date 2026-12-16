// Volatile RTC data store used by the simulator (§5).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <optional>

#include "logic/rtc_data.hpp"

namespace thermo::simulator {

// An in-memory store with no retention across process restart. Starts with an
// empty optional (an invalid cache); donny.py preserves its protocol fields
// across a simulated restart instead of writing them to emulated flash.
class VolatileRtcDataStore final : public logic::RtcDataStore {
  public:
    [[nodiscard]] std::optional<logic::RtcData> load() const noexcept override
    {
        return data_;
    }

    void store(std::optional<logic::RtcData> const& data) noexcept override
    {
        data_ = data;
    }

  private:
    std::optional<logic::RtcData> data_{};
};

}  // namespace thermo::simulator
