// Internal pieces shared by the simulator console's translation units.
//
// The wire format is a flat object: power, the two switches, the RTC cache,
// and the sensor list are settable on input; snapshots also render both LED
// outputs and the simulated DS18B20 devices. These plain structs keep JSON
// parsing, board mutation, and rendering in separate translation units without
// pulling the vendored JSON library into any of them.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include "espidfcpp/wifi_types.hpp"
#include "hal_stub/ds18b20_stub.hpp"
#include "simulator/board_simulator.hpp"
#include "simulator/console_protocol.hpp"
#include "utility/static_vector.hpp"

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
    kInvalidSensors,
    kInvalidRtcData,
    kInvalidRtcNtpTime,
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

struct SensorEntry {
    std::uint8_t number{};
    std::optional<std::int16_t> temperature_centi{};
};

struct SensorFields {
    Presence presence{Presence::kAbsent};
    utility::static_vector<SensorEntry, hal::stub::kDs18b20StubCapacity>
        entries{};
};

// The three AP keys are all-or-nothing: `presence` records that any of them
// appeared, and each per-field presence is set only when that value parsed.
// `rtc_ntp_time` is independent and may appear on its own.
struct RtcFields {
    Presence presence{Presence::kAbsent};
    Presence bssid_presence{Presence::kAbsent};
    Presence channel_presence{Presence::kAbsent};
    Presence valid_presence{Presence::kAbsent};
    Presence ntp_time_key{Presence::kAbsent};
    Presence ntp_time_presence{Presence::kAbsent};
    espidfcpp::Bssid bssid{};
    std::uint8_t channel{};
    bool valid{false};
    std::uint32_t ntp_time{};
};

struct ParsedLine {
    SwitchFields fields;
    SensorFields sensors;
    RtcFields rtc;
    std::string_view sensors_text{};
    ParseError error{ParseError::kNone};
};

[[nodiscard]] ParsedLine parse_line(std::string_view line) noexcept;

// Applies one line's fields and reports whether the board requested a reboot.
[[nodiscard]] RebootRequest apply_fields(const SwitchFields& fields,
                                         const SensorFields& sensors,
                                         const RtcFields& rtc,
                                         BoardSimulator& board) noexcept;

[[nodiscard]] ConsoleDocument snapshot_document(
    const BoardSimulator& board) noexcept;
[[nodiscard]] ConsoleDocument error_document(ParseError error) noexcept;
[[nodiscard]] ConsoleDocument error_with_state_document(
    ParseError error, const BoardSimulator& board) noexcept;

}  // namespace thermo::simulator::detail
