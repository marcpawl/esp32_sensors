// Host tests for `simulator::ConsoleTask` lifecycle.
//
// The task body blocks on stdin until the driver closes it, so the test only
// observes construction, the FreeRTOS task name and state, and the destructor's
// cleanup. All observations are copied out of the scope before any assertion:
// a failed Unity assertion longjmps, which would otherwise skip the destructor
// and leave the task alive for later cases.
#include "unity.h"
#include "unity_test_runner.h"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>

#include <unistd.h>

#include "espidf_cpp/task.hpp"
#include "simulator/board_simulator.hpp"
#include "simulator/console_task.hpp"

namespace {

using thermo::espidf_cpp::Task;
using thermo::espidf_cpp::TaskParams;
using thermo::simulator::BoardSimulator;
using thermo::simulator::ConsoleTask;

constexpr auto kConstructorTimeout = std::chrono::milliseconds{30'000};
constexpr char const kWatchdogTaskName[] = "console_wd";
constexpr std::uint32_t kCancelWatchdogBit = 1U;

// Gives the console task an open stdin with no data, so it blocks in read()
// instead of seeing EOF. Otherwise the case passes only when the runner was
// launched with stdin closed or redirected from /dev/null; an interactive shell
// or an open pipe is the case that used to hang. The write end stays open until
// the scope ends, and the real stdin is restored afterwards.
//
// `dup2` returns its target descriptor on success, so `duplicated` *is*
// stdin: closing it would close the descriptor this fixture installs.
// The destructor restores stdin with another `dup2`, which implicitly
// closes it. GCC's analyzer models the result as a separate descriptor
// and reports a false leak at the constructor's closing brace.
// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic ignored "-Wanalyzer-fd-leak"

class OpenStdinPipe {
  public:
    OpenStdinPipe()
    {
        if (::pipe(fds_) != 0) {
            std::abort();
        }
        do {
            saved_ = ::dup(STDIN_FILENO);
        } while (saved_ < 0 && errno == EINTR);
        if (saved_ < 0) {
            std::abort();
        }
        int duplicated;
        do {
            duplicated = ::dup2(fds_[0], STDIN_FILENO);
        } while (duplicated < 0 && errno == EINTR);
        if (duplicated < 0) {
            std::abort();
        }
        ::close(fds_[0]);
        fds_[0] = -1;
    }

    ~OpenStdinPipe()
    {
        if (saved_ >= 0) {
            ::dup2(saved_, STDIN_FILENO);
            ::close(saved_);
        }
        if (fds_[1] >= 0) {
            ::close(fds_[1]);
        }
    }

    OpenStdinPipe(OpenStdinPipe const&) = delete;
    OpenStdinPipe(OpenStdinPipe&&) = delete;
    OpenStdinPipe& operator=(OpenStdinPipe const&) = delete;
    OpenStdinPipe& operator=(OpenStdinPipe&&) = delete;

  private:
    int fds_[2]{-1, -1};
    int saved_{-1};
};

#pragma GCC diagnostic pop

// NOLINTEND

// A constructor that never returns would leave the test task stuck, so no
// Unity assertion could report the failure. The watchdog aborts after 30
// seconds unless the test notifies it that construction finished.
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

TEST_CASE("console_task: constructor is quick, destructor stops the task",
          "[console_task]")
{
    const OpenStdinPipe open_stdin;
    BoardSimulator board;

    std::chrono::milliseconds elapsed{0};
    TaskHandle_t running_handle = nullptr;
    eTaskState state = eInvalid;
    {
        Task<ConstructorWatchdogRunner> watchdog{
            ConstructorWatchdogRunner{},
            // The test task runs at ESP_TASK_MAIN_PRIO (idle + 1); the
            // watchdog must not preempt it while it is constructing tasks.
            TaskParams{.name = kWatchdogTaskName,
                       .priority = tskIDLE_PRIORITY}};
        {
            const auto start = std::chrono::steady_clock::now();
            ConsoleTask console(board);
            elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start);

            running_handle = xTaskGetHandle(ConsoleTask::task_name);
            if (running_handle != nullptr) {
                state = eTaskGetState(running_handle);
            }
        }
        // Cancel before asserting: a Unity failure longjmps and would leave an
        // armed watchdog to abort the suite 30 seconds later.
        xTaskNotify(watchdog.handle(), kCancelWatchdogBit, eSetBits);
    }

    TEST_ASSERT_TRUE(elapsed < std::chrono::milliseconds{100});
    TEST_ASSERT_NOT_NULL(running_handle);
    TEST_ASSERT_TRUE(state != eDeleted);
    TEST_ASSERT_NULL(xTaskGetHandle(ConsoleTask::task_name));
}
