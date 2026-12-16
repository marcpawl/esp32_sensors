// Firmware-backed store for the retained RTC data (§5).
#include "rtc_storage.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_attr.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <optional>

namespace thermo::logic {
namespace {

// Zero-initialized, so a cold boot starts with an empty optional (an invalid
// cache) and falls back to a full scan.
RTC_DATA_ATTR static std::optional<RtcData> g_rtc_data{};

}  // namespace

std::optional<RtcData> RtcStorage::load() const noexcept
{
    return g_rtc_data;
}

void RtcStorage::store(std::optional<RtcData> const& data) noexcept
{
    g_rtc_data = data;
}

}  // namespace thermo::logic
