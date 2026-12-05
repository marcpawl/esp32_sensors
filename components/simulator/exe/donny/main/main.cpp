// Entry point for the `donny` linux-emulated application.
//
// Builds for the ESP-IDF `linux` target and runs natively on the host. It links
// the pin-free HAL (`hal_stub`), `libespidfcpp`, `liblogic`, and
// `libsimulator`.
//
// Boot order matters: the interactive console task
// (`simulator/console_task.hpp`) starts *before* the `Application` is
// constructed, so a test driver can already drive the stub board (press a
// button, set a temperature) while the application boots, and can keep doing so
// while it runs. NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#pragma GCC diagnostic pop

// NOLINTEND

#include <memory>

#include <cerrno>

#include <cstdio>

#include <sys/prctl.h>

#include "flash_image.hpp"
#include "hal/board_types.hpp"
#include "logic/application.hpp"
#include "logic/board.hpp"
#include "simulator/board_simulator.hpp"
#include "simulator/console_task.hpp"
#include "simulator/restore_hardware.hpp"

namespace {

constexpr char kTag[] = "donny";

// Yama's usual `ptrace_scope=1` allows PTRACE_ATTACH only from an ancestor.
// `scripts/donny.py` starts donny.elf from another terminal, so CLion's
// debugger is a sibling and would get EPERM. Opting in lets any process with
// the same uid attach; donny is a host-only development tool, so that is
// better than weakening the host-wide ptrace setting.
void allow_debugger_attach() noexcept
{
    if (prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY) != 0) {
        const int error = errno;
        ESP_LOGW(kTag, "prctl(PR_SET_PTRACER) failed: errno %d", error);
    }
}

// Sends ESP-IDF's log output to stderr.
//
// The console task's protocol owns stdout (one JSON document per line), but
// ESP-IDF logs to stdout by default (`esp_log_vprint_func = &vprintf`), and the
// stub devices log whenever they are written to. Without this, applying a line
// that sets an LED would interleave a "Green: On" log line with the protocol
// output. Diagnostics stay readable on stderr; the protocol stays parseable.
[[nodiscard]] int log_to_stderr(const char* format, va_list args) noexcept
{
    return std::vfprintf(stderr, format, args);
}

// Installs the redirect at static-initialization time, before the scheduler
// starts. Doing it inside `app_main` is too late: the port layer logs
// "Starting scheduler" first, which would land on stdout and prepend a stray
// line to the protocol stream.
struct LogRedirect {
    LogRedirect() noexcept { esp_log_set_vprintf(&log_to_stderr); }
};

[[maybe_unused]] const LogRedirect kLogRedirect{};

}  // namespace

extern "C" void app_main(void)
{
    // Match the compile-time maximum so ESP_LOGD is emitted for every tag.
    esp_log_level_set("*", ESP_LOG_DEBUG);
    ESP_LOGI(kTag, "donny running (linux emulation)");

    // Before the first NVS access, so the hook is in place when
    // `restore_hardware()` opens its namespace.
    ESP_ERROR_CHECK(thermo::simulator::install_persistent_flash() ? ESP_OK
                                                                  : ESP_FAIL);

    allow_debugger_attach();
    thermo::simulator::BoardSimulator board;

    thermo::simulator::restore_hardware(board);

    // Started before the application, so a driver can set up the board while
    // the application boots.
    thermo::simulator::ConsoleTask console(board);

    ESP_LOGD(kTag, "Console task started: %s", console.name());

    thermo::logic::Application app(board);

    ESP_LOGD(kTag, "Application constructed: %p", &app);

    // Wait until the power is turned on.
    ESP_LOGD(kTag, "Waiting for board power");
    while (board.power_.load() ==
           thermo::simulator::BoardSimulator::Power::Off) {
        ESP_LOGI(kTag, "Board is power OFF");
        thermo::espidfcpp::vTaskDelay(std::chrono::seconds{60});
    }

    ESP_LOGD(kTag, "Board is powered on");
    app.application_main();
}
