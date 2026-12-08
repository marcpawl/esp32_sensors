// Software implementation of the ESP-IDF deep-sleep call used by
// `espidfcpp::deep_sleep` on the linux target.
//
// Real deep sleep never returns and wakes by rebooting. The stub simulates this
// by sleeping for at least the requested duration and then exiting the process
// with status 0.

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_sleep.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <thread>

extern "C" void esp_deep_sleep(uint64_t time_in_us)
{
    const auto duration = std::chrono::microseconds{time_in_us};
    const auto deadline = std::chrono::steady_clock::now() + duration;
    // Sleep in steps so an early wake does not return before the deadline.
    while (std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_until(deadline);
    }
    std::exit(0);
}
