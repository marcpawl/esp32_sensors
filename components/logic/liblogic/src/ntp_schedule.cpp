// The NTP cadence decision (§3.4).
#include "logic/ntp_schedule.hpp"

namespace thermo::logic {

bool ntp_sync_due(std::uint32_t last_sync_epoch,
                  std::int64_t now_epoch) noexcept
{
    if (last_sync_epoch == 0) {
        return true;
    }
    const auto last = static_cast<std::int64_t>(last_sync_epoch);
    if (now_epoch < last) {
        return true;
    }
    return now_epoch - last > kMinNtpInterval.count();
}

}  // namespace thermo::logic
