// Interactive console task for host-side emulated applications (test driver).
//
// stdin carries one JSON object per line and stdout carries the resulting
// `MODEL ` line. ESP-IDF's log output goes to stdout by default
// (`esp_log_vprint_func = &vprintf`), so `app_main` redirects it to stderr;
// otherwise a stub device logging while a line is applied would corrupt the
// document.
#include "simulator/console_task.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

#include <errno.h>
#include <unistd.h>

#include "logic/reboot.hpp"
#include "simulator/console_protocol.hpp"

namespace thermo::simulator {
namespace {

constexpr char const* const kTag = "console";

// Size of the line buffer. A full snapshot of the stub board is well under
// 1 KiB; the generous bound leaves room for a driver to send a longer document
// (for example a sensor list with long ROM IDs) without truncation.
constexpr std::size_t kLineCapacity = 4096;

enum class LineStatus : std::uint8_t {
    kLine,
    kNoMoreInput,
    kSkipped,
};

struct LineRead {
    LineStatus status{LineStatus::kNoMoreInput};
    std::size_t length{0};
};

// Consumes stdin up to and including the next newline (or end of input).
void discard_through_newline()
{
    while (true) {
        char discarded = '\0';
        const ssize_t count = ::read(STDIN_FILENO, &discarded, 1);
        if (count < 0 && errno == EINTR) {
            espidf_cpp::vTaskDelay(std::chrono::seconds{1});
            continue;
        }
        if (count <= 0 || discarded == '\n') {
            return;
        }
    }
}

// Reads one line into `buffer` and reports its length, without the newline.
//
// `kNoMoreInput` covers both EOF and a read failure: neither can be resumed by
// this task. `kSkipped` marks a line too long for the buffer (the excess is
// drained so the next read starts at a line boundary) rather than silently
// truncating a document.
//
// This is a hand-written reader rather than `std::fgets` because on the ESP-IDF
// `linux` target the FreeRTOS port drives the scheduler from a `SIGALRM` tick
// and installs that handler with `sa_flags = 0` — no `SA_RESTART`. A signal
// with no `SA_RESTART` makes any blocking read return early, and `fgets` cannot
// tell "interrupted" from "end of file": it sets the sticky error flag and
// returns `NULL`. Reading interactively therefore looked exactly like EOF, and
// the task shut its input down at the first tick (a pipe only appeared to work
// because the data was already buffered). `read()` keeps `errno`, so an `EINTR`
// can simply be resumed — and it is also what clears a spurious `stdin` error
// flag, since that flag lives on the `FILE` and the handle is read directly
// here.
//
// The result carries only a status and a length, not a `std::string`: the
// buffer already holds the line and `apply_line()` takes a `string_view`.
LineRead read_line(std::array<char, kLineCapacity>& buffer)
{
    std::size_t length = 0;
    while (true) {
        // One byte at a time, so nothing past the newline is consumed: bytes
        // that arrive together (a write-then-read driver) stay available for
        // the next call. Reads are only made when the line is incomplete, so
        // the usual case costs no extra syscall.
        const ssize_t count = ::read(STDIN_FILENO, &buffer[length], 1);
        if (count < 0) {
            if (errno == EINTR) {
                // The scheduler tick interrupted us; this is not end of input.
                // Yield before retrying: an immediate retry keeps this task
                // runnable, starving tasks of lower priority (including test
                // runners). Use the chrono helper, which rounds up by one tick:
                // with the default CONFIG_FREERTOS_HZ=100, pdMS_TO_TICKS(1) is
                // zero, so a raw FreeRTOS delay would not yield at all.
                espidf_cpp::vTaskDelay(std::chrono::seconds{1});
                continue;
            }
            ESP_LOGE(kTag, "stdin read failed: %s", std::strerror(errno));
            return {LineStatus::kNoMoreInput, 0};
        }
        if (count == 0) {
            // End of input. A final line without a newline is still delivered.
            if (length == 0) {
                return {LineStatus::kNoMoreInput, 0};
            }
            break;
        }
        if (buffer[length] == '\n') {
            break;
        }
        ++length;
        if (length == buffer.size()) {
            // The line is longer than any document the protocol allows. Discard
            // the remainder so the next read starts at a line boundary.
            discard_through_newline();
            ESP_LOGW(kTag, "discarded an over-long line");
            return {LineStatus::kSkipped, 0};
        }
    }
    // Tolerate CRLF from a driver on another platform.
    if (length > 0 && buffer[length - 1] == '\r') {
        --length;
    }
    return {LineStatus::kLine, length};
}

}  // namespace

ConsoleRunner::ConsoleRunner(BoardSimulator& board) noexcept : board_(board) {}

// `[[noreturn]]`, as required by `espidf_cpp::Task<Runner>`.
[[noreturn]] void ConsoleRunner::run() noexcept
{
    std::array<char, kLineCapacity> buffer{};

    while (true) {
        const LineRead line = read_line(buffer);
        if (line.status == LineStatus::kNoMoreInput) {
            // EOF: the driver closed the pipe. Nothing more can arrive, so
            // stop reading and idle instead of spinning on stdin (which would
            // burn a core and flood the log with protocol errors).
            while (true) {
                vTaskDelay(pdMS_TO_TICKS(60 * 1000));
            }
        }
        if (line.status == LineStatus::kSkipped || line.length == 0) {
            // Blank line (or an over-long one, already drained): ignore it so
            // a driver may use blank lines as separators.
            continue;
        }

        const ConsoleResponse response =
            apply_line(std::string_view{buffer.data(), line.length}, board_);
        std::fprintf(stdout, "MODEL %s\n", response.document.c_str());
        std::fflush(stdout);
        if (response.reboot == RebootRequest::kYes) {
            logic::reboot();
        }
    }
}

ConsoleTask::ConsoleTask(simulator::BoardSimulator& board)
    : espidf_cpp::Task<ConsoleRunner>(
          ConsoleRunner(board),
          espidf_cpp::TaskParams{.name = ConsoleTask::task_name})
{
}

}  // namespace thermo::simulator
