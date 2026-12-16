// Firmware-backed store for the retained RTC data (§5).
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <optional>

#include "logic/rtc_data.hpp"

namespace thermo::logic {

// Reads and writes the firmware's `RTC_DATA_ATTR` data block, which survives
// deep sleep on the ESP32-S3.
class RtcStorage final : public RtcDataStore {
  public:
    [[nodiscard]] std::optional<RtcData> load() const noexcept override;
    void store(std::optional<RtcData> const& data) noexcept override;
};

}  // namespace thermo::logic
