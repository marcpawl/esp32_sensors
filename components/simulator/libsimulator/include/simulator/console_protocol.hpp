// JSON protocol for the host-side simulator console.
//
// The task reads one JSON object per line and writes one complete board
// snapshot per line. `apply_line()` owns the JSON work so the task's stdin
// loop stays a small translation unit, and the protocol can be exercised
// independently of the blocking reader.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "simulator/board_simulator.hpp"
#include "utility/static_string.hpp"

namespace thermo::simulator {

// Error documents with state and a full three-sensor snapshot are the longest
// responses; 512 characters leaves room for the fixed field names, sensor ROM
// IDs, temperatures, and both string values.
constexpr std::size_t kConsoleDocumentCapacity = 512;
using ConsoleDocument = utility::static_string<kConsoleDocumentCapacity>;

enum class RebootRequest : std::uint8_t {
    kNo,
    kYes,
};

/** Result of applying one protocol line to the board.
 *
 * `document` is the JSON document to emit after the `MODEL ` prefix. `reboot`
 * reports that the board requested a reboot; the caller must emit `document`
 * before rebooting.
 */
struct ConsoleResponse {
    ConsoleDocument document;
    RebootRequest reboot;
};

/** Applies one protocol line to `board` and renders the response.
 *
 * Malformed input yields an error document. Fields that cannot be set through
 * the board's interface are reported but ignored on input, so the task's own
 * output round-trips unchanged.
 */
[[nodiscard]] ConsoleResponse apply_line(std::string_view line,
                                         BoardSimulator& board) noexcept;

}  // namespace thermo::simulator
