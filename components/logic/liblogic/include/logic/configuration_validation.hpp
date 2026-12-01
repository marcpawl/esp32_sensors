// Validation rules for the persisted configuration (§5.1.1).
//
// Part of the `liblogic` component: deciding whether a candidate
// `ConfigurationData` may be written to NVS is application behaviour, and it is
// pure (no I/O, no ESP-IDF), so the config page and the host tests share one
// implementation.
//
// A validator returns one entry per rejected field, with a message that has
// static storage duration (the renderer copies it into the page). Validation is
// strict: any rejected field means the whole candidate is invalid.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "logic/configuration_data.hpp"
#include "utility/static_vector.hpp"

namespace thermo::logic {

// Field ranges shared with the config page, so the HTML limits and the server
// rules cannot drift apart.
inline constexpr std::uint8_t kMinWifiChannel = 1;
inline constexpr std::uint8_t kMaxWifiChannel = 13;

// The messages the validator (and the submission parser, for a value it cannot
// even represent) attach to a rejected field.
inline constexpr std::string_view kSsidMessage = "SSID must be 1-32 characters";
inline constexpr std::string_view kStationSsidMessage =
    "Station SSID must be at most 32 characters";
inline constexpr std::string_view kPasswordMessage =
    "Password must be 8-63 characters";
inline constexpr std::string_view kChannelMessage = "Channel must be 1-13";
inline constexpr std::string_view kVisibilityMessage =
    "Visibility must be visible or hidden";

// The editable configuration fields, in page order. The form renderer and the
// submission parser both key their per-field data off this enum.
// (`ConfigurationField` and `kConfigurationFieldCount` are defined next to the
// data they describe, in `configuration_data.hpp`.)

// One rejected field. `message` is a string literal, so it outlives the result.
struct ConfigurationError {
    ConfigurationField field;
    std::string_view message;
};

// At most one error per field, so the result never allocates.
using ConfigurationErrors =
    thermo::utility::static_vector<ConfigurationError,
                                   kConfigurationFieldCount>;

struct ConfigurationValidationResult {
    ConfigurationErrors errors{};

    [[nodiscard]] bool ok() const noexcept { return errors.empty(); }
};

// Validates every editable field of `data`.
//
// Rules (§5.1.1 and IEEE 802.11):
//   * AP SSID: 1-32 characters;
//   * AP password: 8-63 characters;
//   * channel: 1-13;
//   * visibility: one of the two enumerated values;
//   * station SSID: 0-32 characters (empty means "no station");
//   * station password: 8-63 characters, or empty when the station SSID is
//     empty (the password is then optional).
//
// Unrepresentable values (longer than a field's capacity) cannot reach this
// function: `static_string` asserts on assignment instead.
[[nodiscard]] ConfigurationValidationResult validate_configuration(
    ConfigurationData const& data) noexcept;

}  // namespace thermo::logic
