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
inline constexpr std::uint8_t kMinAccessPointConnections = 1;
inline constexpr std::uint8_t kMaxAccessPointConnections = 4;

// The editable configuration fields, in page order. The form renderer and the
// submission parser both key their per-field data off this enum.
enum class ConfigurationField : std::uint8_t {
    kAccessPointSsid,
    kAccessPointPassword,
    kAccessPointChannel,
    kAccessPointMaxConnections,
    kAccessPointVisibility,
    kStationSsid,
    kStationPassword,
};

// Number of values in `ConfigurationField`.
inline constexpr std::size_t kConfigurationFieldCount = 7;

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
//   * max connections: 1-4;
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
