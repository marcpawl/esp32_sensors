// Release download URL and OTA application orchestration.
//
// Part of the `liblogic` component so the firmware and host tests share the
// URL shape and the decision to apply only a strictly newer release. The
// downloader/flasher is injected, so host tests use a fake and the chip
// implementation lives behind `libespidfcpp`.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

#include "logic/firmware_version.hpp"
#include "logic/receiver_response.hpp"
#include "utility/static_string.hpp"

namespace thermo::logic {

// Release assets live at the tag's GitHub release download URL.
inline constexpr std::string_view kOtaReleaseUrlPrefix =
    "https://github.com/marcpawl/esp32_sensors/releases/download/";
inline constexpr std::string_view kOtaAssetFilename = "mcgowan.bin";
inline constexpr std::size_t kMaxOtaUrlLength = kOtaReleaseUrlPrefix.size() +
                                                kMaxReleaseTagLength + 1 +
                                                kOtaAssetFilename.size();

using OtaUrl = utility::static_string<kMaxOtaUrlLength>;

enum class OtaResult : std::uint8_t { failed = 0, success };

// Outcome of the automatic-update policy driven by a readings response.
enum class AutomaticUpdateResult : std::uint8_t {
    skipped = 0,
    failed,
    rebooted,
};

// Builds the asset URL for a valid release tag. Returns `std::nullopt` for
// an invalid tag rather than constructing a URL that cannot exist.
[[nodiscard]] std::optional<OtaUrl> make_ota_url(std::string_view tag) noexcept;

// Applies a release strictly newer than `current_version`. `Applier` is
// called as `applier(char const* url)` and returns `OtaResult`; it owns the
// download, validation, inactive-slot write, and boot-slot switch. The
// orchestrator never calls it for equal, older, downgrading, or invalid tags.
template<typename Applier>
class OtaUpdate {
  public:
    explicit OtaUpdate(Applier applier) noexcept
        : applier_(std::forward<Applier>(applier))
    {
    }

    [[nodiscard]] OtaResult apply(
        std::string_view tag,
        std::string_view current_version = kFirmwareVersion) noexcept
    {
        if (!is_newer_release(current_version, tag)) {
            return OtaResult::failed;
        }
        const std::optional<OtaUrl> url = make_ota_url(tag);
        if (!url.has_value()) {
            return OtaResult::failed;
        }
        return applier_(url->c_str());
    }

  private:
    Applier applier_;
};

// Applies an update automatically only when enabled and the receiver
// response reports a strictly newer release. On success it invokes `reboot`
// after the applier finishes; on failure it returns so the caller can keep
// running the current firmware and continue its wake cycle.
template<typename Applier, typename Reboot>
class AutomaticOtaUpdate {
  public:
    AutomaticOtaUpdate(Applier applier, Reboot reboot) noexcept
        : update_(std::forward<Applier>(applier)),
          reboot_(std::forward<Reboot>(reboot))
    {
    }

    [[nodiscard]] AutomaticUpdateResult apply(
        bool enabled, ReceiverResponse const& response,
        std::string_view current_version = kFirmwareVersion) noexcept
    {
        if (!enabled || !is_update_available(response, current_version)) {
            return AutomaticUpdateResult::skipped;
        }
        if (update_.apply(response.latest_tag.c_str(), current_version) !=
            OtaResult::success) {
            return AutomaticUpdateResult::failed;
        }
        reboot_();
        return AutomaticUpdateResult::rebooted;
    }

  private:
    OtaUpdate<Applier> update_;
    Reboot reboot_;
};

}  // namespace thermo::logic
