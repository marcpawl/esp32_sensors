// Bounded retry/drop loop for uploading a measurement sample.
//
// Part of the `liblogic` component so the firmware and the host tests share one
// implementation. The uploader owns only the attempt/backoff policy; the actual
// POST is injected as a callable and the wait as a sleeper, so host tests can
// script both. A sample that cannot be delivered within the attempt budget is
// dropped rather than buffered for a later boot.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <cstddef>
#include <utility>

#include "esp_log.h"
#include "logic/payload.hpp"

namespace thermo::logic {

// Five attempts in total: the first immediately, then one after each backoff.
inline constexpr std::size_t kPostAttempts = 5;

// First backoff; each later one doubles (5 s, 10 s, 20 s, 40 s).
inline constexpr std::chrono::milliseconds kInitialPostBackoff =
    std::chrono::seconds{5};

// Attempt::operator()(Payload const&) performs one POST and reports success.
// Sleeper::sleep(std::chrono::milliseconds) waits before the next attempt.
template<typename Attempt, typename Sleeper>
class MeasurementUploader {
  public:
    MeasurementUploader(Attempt attempt, Sleeper& sleeper) noexcept
        : attempt_(std::forward<Attempt>(attempt)), sleeper_(sleeper)
    {
    }

    [[nodiscard]] bool post(SensorsSample const& sample) noexcept
    {
        // Build the body once; every attempt sends the same bytes.
        return post(build_json(sample));
    }

    [[nodiscard]] bool post(Payload const& payload) noexcept
    {
        std::chrono::milliseconds delay = kInitialPostBackoff;
        for (std::size_t attempt = 0; attempt < kPostAttempts; ++attempt) {
            if (attempt != 0) {
                sleeper_.sleep(delay);
                delay *= 2;
            }
            if (attempt_(payload)) {
                return true;
            }
        }
        ESP_LOGW(kTag, "dropping a sample after %u failed uploads",
                 static_cast<unsigned>(kPostAttempts));
        return false;
    }

  private:
    constexpr static char const* const kTag = "MeasurementUploader";

    Attempt attempt_;
    Sleeper& sleeper_;
};

}  // namespace thermo::logic
