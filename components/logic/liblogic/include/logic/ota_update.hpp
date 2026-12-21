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

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

#include "espidfcpp/http_server_types.hpp"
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

// Lifecycle of a manual update started from the configuration page.
enum class ManualUpdateState : std::uint8_t {
    idle = 0,
    starting,
    pending,
    running,
    success,
    failure,
};

[[nodiscard]] constexpr std::string_view manual_update_state_text(
    ManualUpdateState state) noexcept
{
    switch (state) {
        case ManualUpdateState::idle:
            return "idle";
        case ManualUpdateState::starting:
            return "starting";
        case ManualUpdateState::pending:
            return "pending";
        case ManualUpdateState::running:
            return "running";
        case ManualUpdateState::success:
            return "success";
        case ManualUpdateState::failure:
            return "failure";
    }
    return "idle";
}

// Fields posted to `POST /update`.
inline constexpr std::string_view kUpdateLatestField = "latest";

using UpdateTag = utility::static_string<kMaxReleaseTagLength>;

// Parses exactly one `latest=<valid-release-tag>` field, rejecting anything
// missing, duplicated, truncated, oversized, or invalid.
[[nodiscard]] std::optional<UpdateTag> parse_update_request(
    espidfcpp::HttpRequest const& request) noexcept;

// Writes the manual update status the page polls from `GET /update`.
template<std::size_t Capacity>
void write_manual_update_json(ManualUpdateState state,
                              std::string_view latest_tag,
                              utility::static_string<Capacity>& out) noexcept
{
    out += R"json({"state":")json";
    const std::string_view state_text = manual_update_state_text(state);
    out.append(state_text.data(), state_text.size());
    out += R"json(","latest":)json";
    if (latest_tag.empty()) {
        out += "null";
    } else {
        out += '"';
        out.append(latest_tag.data(), latest_tag.size());
        out += '"';
    }
    out += '}';
}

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

// One manual update requested from the configuration page. `start()` validates
// and records the release; the configuration web task later calls
// `apply_pending()`, which performs the blocking download and records whether
// it succeeded. A failed update can be started again.
template<typename Applier>
class ManualOtaUpdate {
  public:
    enum class StartResult : std::uint8_t {
        started = 0,
        busy,
        unavailable,
    };

    explicit ManualOtaUpdate(Applier applier) noexcept
        : applier_(std::forward<Applier>(applier))
    {
    }

    [[nodiscard]] StartResult start(
        std::string_view tag,
        std::string_view current_version = kFirmwareVersion) noexcept
    {
        if (!is_newer_release(current_version, tag)) {
            return StartResult::unavailable;
        }
        const std::optional<OtaUrl> url = make_ota_url(tag);
        if (!url.has_value()) {
            return StartResult::unavailable;
        }

        ManualUpdateState expected = state_.load(std::memory_order_acquire);
        for (;;) {
            if (expected != ManualUpdateState::idle &&
                expected != ManualUpdateState::failure) {
                return StartResult::busy;
            }
            if (state_.compare_exchange_weak(expected,
                                             ManualUpdateState::starting,
                                             std::memory_order_acq_rel)) {
                break;
            }
        }

        latest_tag_.clear();
        latest_tag_.append(tag.data(), tag.size());
        url_ = *url;
        state_.store(ManualUpdateState::pending, std::memory_order_release);
        return StartResult::started;
    }

    [[nodiscard]] bool pending() const noexcept
    {
        return state_.load(std::memory_order_acquire) ==
               ManualUpdateState::pending;
    }

    [[nodiscard]] bool active() const noexcept
    {
        const ManualUpdateState state = state_.load(std::memory_order_acquire);
        return state == ManualUpdateState::starting ||
               state == ManualUpdateState::pending ||
               state == ManualUpdateState::running;
    }

    // Applies the pending update. Called only by the web task; returns
    // `failed` when there is nothing pending.
    [[nodiscard]] OtaResult apply_pending() noexcept
    {
        ManualUpdateState expected = ManualUpdateState::pending;
        if (!state_.compare_exchange_strong(expected,
                                            ManualUpdateState::running,
                                            std::memory_order_acq_rel)) {
            return OtaResult::failed;
        }
        const OtaResult result = applier_(url_.c_str());
        state_.store(result == OtaResult::success ? ManualUpdateState::success
                                                  : ManualUpdateState::failure,
                     std::memory_order_release);
        return result;
    }

    [[nodiscard]] ManualUpdateState state() const noexcept
    {
        return state_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::string_view latest_tag() const noexcept
    {
        return {latest_tag_.c_str(), latest_tag_.size()};
    }

  private:
    Applier applier_;
    OtaUrl url_{};
    UpdateTag latest_tag_{};
    std::atomic<ManualUpdateState> state_{ManualUpdateState::idle};
};

}  // namespace thermo::logic
