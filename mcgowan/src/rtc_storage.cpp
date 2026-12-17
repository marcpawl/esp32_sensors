// Firmware-backed store for the retained RTC data (§5).
#include "rtc_storage.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_attr.h"
#pragma GCC diagnostic pop

// NOLINTEND

namespace thermo::logic {
namespace {

// Zero-initialized, so a cold boot starts in the NotStored state and falls
// back to a full scan.
RTC_DATA_ATTR static RtcData g_rtc_data{};

}  // namespace

RtcData RtcStorage::load() const noexcept
{
    return g_rtc_data;
}

void RtcStorage::store(RtcData const& data) noexcept
{
    g_rtc_data = data;
}

}  // namespace thermo::logic
