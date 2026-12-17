// Volatile RTC data store used by the simulator (§5).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include "logic/rtc_data.hpp"

namespace thermo::simulator {

// An in-memory store with no retention across process restart. Starts in the
// NotStored state; donny.py preserves its protocol fields across a simulated
// restart instead of writing them to emulated flash.
class VolatileRtcDataStore final : public logic::RtcDataStore {
  public:
    [[nodiscard]] logic::RtcData load() const noexcept override
    {
        return data_;
    }

    void store(logic::RtcData const& data) noexcept override { data_ = data; }

  private:
    logic::RtcData data_{};
};

}  // namespace thermo::simulator
