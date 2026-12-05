// Internal pieces shared by the simulator console's translation units.
//
// The wire format is a flat object: power and the two switches are settable on
// input; snapshots also render both LED outputs. These plain structs keep JSON
// parsing, board mutation, and rendering in separate translation units without
// pulling the vendored JSON library into any of them.
#pragma once

#include <cstdint>
#include <string_view>

#include "simulator/board_simulator.hpp"
#include "simulator/console_protocol.hpp"

namespace thermo::simulator::detail {

enum class ParseStatus : std::uint8_t {
    kFailed,
    kSucceeded,
};

enum class ParseError : std::uint8_t {
    kNone,
    kMalformedJson,
    kDocumentNotObject,
    kInvalidPower,
};

enum class Presence : std::uint8_t {
    kAbsent,
    kPresent,
};

enum class SwitchValue : std::uint8_t {
    kOff,
    kOn,
};

struct SwitchField {
    Presence presence{Presence::kAbsent};
    SwitchValue value{SwitchValue::kOff};
};

struct SwitchFields {
    SwitchField power;
    SwitchField config;
    SwitchField run;
};

struct ParsedLine {
    SwitchFields fields;
    ParseError error{ParseError::kNone};
};

[[nodiscard]] ParsedLine parse_line(std::string_view line) noexcept;

// Applies one line's fields and reports whether the board requested a reboot.
[[nodiscard]] RebootRequest apply_fields(const SwitchFields& fields,
                                         BoardSimulator& board) noexcept;

[[nodiscard]] ConsoleDocument snapshot_document(
    const BoardSimulator& board) noexcept;
[[nodiscard]] ConsoleDocument error_document(ParseError error) noexcept;
[[nodiscard]] ConsoleDocument error_with_state_document(
    ParseError error, const BoardSimulator& board) noexcept;

}  // namespace thermo::simulator::detail
