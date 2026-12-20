// Firmware version identity and GitHub release-tag comparison.
//
// Part of the `liblogic` component: the firmware embeds its branch-and-date
// version at build time, and both the config page and the readings-response
// path compare it against the latest release tag reported by the receiver.
// Keeping the parser and ordering rules pure makes them host-testable and
// independent of any ESP-IDF dependency.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace thermo::logic {

// Longest tag accepted by `parse_release_tag`: three 32-bit decimal
// components, two dots, the leading `v`, the `-`, and the eight-digit date.
inline constexpr std::size_t kMaxReleaseTagLength = 42;

// The data embedded into the image: `<branch>-<UTC date>`, for example
// `v0.1-20261219`. A build without the compile definition is never a release
// and therefore never offers an update.
#ifdef THERMO_FIRMWARE_VERSION
inline constexpr std::string_view kFirmwareVersion = THERMO_FIRMWARE_VERSION;
#else
inline constexpr std::string_view kFirmwareVersion = "v0.0-19700101";
#endif

// A parsed release tag in the form `v<major>.<minor>[-<patch>]-<YYYYMMDD>`.
// Ordering compares the numeric version components first, then the date.
struct ReleaseTag {
    std::uint32_t major_ = 0;
    std::uint32_t minor_ = 0;
    std::uint32_t patch_ = 0;
    std::uint32_t date_ = 0;

    [[nodiscard]] constexpr bool operator==(ReleaseTag const&) const noexcept =
        default;
    [[nodiscard]] constexpr auto operator<=>(ReleaseTag const&) const noexcept =
        default;
};

// Parses exactly one release tag. Returns `std::nullopt` for any other shape,
// non-numeric component, out-of-range number, or invalid calendar date.
[[nodiscard]] std::optional<ReleaseTag> parse_release_tag(
    std::string_view text) noexcept;

// True only when both tags parse and `candidate` is strictly newer than
// `current`. Equal tags, older dates, older version prefixes, downgrades, and
// any unparseable tag are not newer.
[[nodiscard]] bool is_newer_release(std::string_view current,
                                    std::string_view candidate) noexcept;

}  // namespace thermo::logic
