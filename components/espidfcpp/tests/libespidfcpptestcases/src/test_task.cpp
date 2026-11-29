// Tests for `espidf_cpp::Task` and the `espidf_cpp::vTaskDelay` wrapper.
//
// The wrapper converts a `std::chrono::milliseconds` duration to FreeRTOS
// ticks and forwards it to FreeRTOS's `vTaskDelay()`. On both targets this
// exercises the real scheduling wrapper, so the cases use short
// delays. The Task case checks that construction does not wait for a blocked
// runner to finish.

#include "unity.h"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

#include "espidf_cpp/task.hpp"

TEST_CASE("espidf_cpp task: vTaskDelay accepts a zero delay",
          "[espidf_cpp_task]")
{
    thermo::espidf_cpp::vTaskDelay(std::chrono::milliseconds{0});
    TEST_ASSERT_TRUE(true);
}

TEST_CASE("espidf_cpp task: vTaskDelay accepts a non-zero delay",
          "[espidf_cpp_task]")
{
    thermo::espidf_cpp::vTaskDelay(std::chrono::milliseconds{1});
    TEST_ASSERT_TRUE(true);
}

TEST_CASE("espidf_cpp task: vTaskDelay delays", "[espidf_cpp_task]")
{
    constexpr auto delay = std::chrono::milliseconds{500};
    auto const before = std::chrono::steady_clock::now();
    thermo::espidf_cpp::vTaskDelay(delay);
    auto const after = std::chrono::steady_clock::now();
    auto const actual_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(after - before)
            .count();
    if (actual_ms < delay.count()) {
        char message[96];
        std::snprintf(message, sizeof(message),
                      "expected >= %lld ms, actual %lld ms",
                      static_cast<long long>(delay.count()),
                      static_cast<long long>(actual_ms));
        TEST_FAIL_MESSAGE(message);
    }
}

namespace {

// Distinctive and shorter than CONFIG_FREERTOS_MAX_TASK_NAME_LEN (16), so
// FreeRTOS cannot truncate it when looking the task up by name.
constexpr char const kBlockedTaskName[] = "ctor_blocked";
constexpr char const kWatchdogTaskName[] = "ctor_timeout";
// The 30-second limit applies to the constructor returning, not to observing
// the runner's state afterwards.
constexpr auto kConstructorTimeout = std::chrono::milliseconds{30'000};
constexpr auto kStateWaitTimeout = std::chrono::seconds{1};
constexpr auto kPollInterval = std::chrono::milliseconds{1};
constexpr std::uint32_t kCancelWatchdogBit = 1U;

// `Task<Runner>` requires a `[[noreturn]] void run() noexcept`. This runner
// only delays, so the constructor can return only if it does not wait for
// `run()` to finish. The Task destructor deletes the still-blocked task.
class BlockedRunner {
  public:
    [[noreturn]] void run() noexcept
    {
        while (true) {
            thermo::espidf_cpp::vTaskDelay(std::chrono::seconds{60});
        }
    }
};

// Hard timeout for a constructor that never returns: the test task would be
// stuck inside it, so no Unity assertion could report the failure. The test
// notifies this task once the constructor has returned; the task then idles
// until its destructor deletes it.
class ConstructorWatchdogRunner {
  public:
    [[noreturn]] void run() noexcept
    {
        const BaseType_t cancelled = xTaskNotifyWait(
            0U, kCancelWatchdogBit, nullptr,
            pdMS_TO_TICKS(
                static_cast<std::uint32_t>(kConstructorTimeout.count())));
        if (cancelled == pdFALSE) {
            std::abort();
        }
        while (true) {
            thermo::espidf_cpp::vTaskDelay(std::chrono::seconds{60});
        }
    }
};

}  // namespace

TEST_CASE("espidf_cpp task: constructor returns while the runner blocks",
          "[espidf_cpp_task]")
{
    using thermo::espidf_cpp::Task;
    using thermo::espidf_cpp::TaskParams;

    std::chrono::milliseconds construction_time{0};
    TaskHandle_t created_handle = nullptr;
    TaskHandle_t named_handle = nullptr;
    eTaskState observed_state = eInvalid;
    {
        Task<ConstructorWatchdogRunner> watchdog{
            ConstructorWatchdogRunner{},
            TaskParams{.name = kWatchdogTaskName,
                       .priority = tskIDLE_PRIORITY + 6}};
        {
            const auto start = std::chrono::steady_clock::now();
            Task<BlockedRunner> task{BlockedRunner{},
                                     TaskParams{.name = kBlockedTaskName}};
            construction_time =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start);

            created_handle = task.handle();
            const auto deadline =
                std::chrono::steady_clock::now() + kStateWaitTimeout;
            do {
                named_handle = xTaskGetHandle(kBlockedTaskName);
                if (named_handle != nullptr) {
                    observed_state = eTaskGetState(named_handle);
                    if (observed_state == eBlocked ||
                        observed_state == eDeleted ||
                        observed_state == eInvalid) {
                        break;
                    }
                }
                thermo::espidf_cpp::vTaskDelay(kPollInterval);
            } while (std::chrono::steady_clock::now() < deadline);
        }
        // Cancel before any assertion: a failed Unity assertion longjmps and
        // would otherwise leave an armed watchdog to abort the whole suite.
        xTaskNotify(watchdog.handle(), kCancelWatchdogBit, eSetBits);
    }

    // Both tasks are destroyed before the assertions, so a failure cannot
    // leave either one alive.
    TEST_ASSERT_TRUE(construction_time < kConstructorTimeout);
    TEST_ASSERT_NOT_NULL(created_handle);
    TEST_ASSERT_NOT_NULL(named_handle);
    TEST_ASSERT_EQUAL_PTR(created_handle, named_handle);
    TEST_ASSERT_EQUAL(eBlocked, observed_state);
    TEST_ASSERT_NULL(xTaskGetHandle(kBlockedTaskName));
}
