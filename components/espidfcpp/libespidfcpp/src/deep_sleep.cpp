#include "espidfcpp/deep_sleep.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_sleep.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>
#include <cstdlib>

#include <cassert>
#include <limits>

namespace thermo::espidfcpp {

[[noreturn]] void deep_sleep(std::chrono::seconds duration) noexcept
{
    if (duration.count() < 0) {
        assert(false && "deep_sleep duration must not be negative");
        std::abort();
    }

    const auto seconds = static_cast<std::uint64_t>(duration.count());
    constexpr std::uint64_t max_seconds =
        std::numeric_limits<std::uint64_t>::max() / 1000000ULL;
    if (seconds > max_seconds) {
        assert(false && "deep_sleep duration overflows microseconds");
        std::abort();
    }

    esp_deep_sleep(seconds * 1000000ULL);

    // Real deep sleep never returns; the linux stub exits the process.
    assert(false && "deep_sleep returned unexpectedly");
    std::abort();
}

}  // namespace thermo::espidfcpp
