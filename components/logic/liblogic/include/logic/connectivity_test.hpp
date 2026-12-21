// The bounded connectivity test: station, NTP, then destination (§5.1.1, §6).
//
// The state machine is a template over the three probes so host tests can
// drive it with fakes and an explicit clock. The chip runs the same steps from
// a small task; each blocking probe call is bounded by its own timeout.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#include "esp_err.h"
#pragma GCC diagnostic pop
// NOLINTEND

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>

#include "espidfcpp/http_client.hpp"
#include "espidfcpp/http_server_types.hpp"
#include "espidfcpp/wifi_types.hpp"
#include "logic/configuration_data.hpp"
#include "logic/configuration_validation.hpp"
#include "logic/operational_data.hpp"
#include "logic/receiver_response.hpp"
#include "utility/static_string.hpp"
#include "utility/to_string.hpp"

namespace thermo::logic {

// The form field names the test endpoint accepts.
inline constexpr char kTestStationSsidField[] = "sta_ssid";
inline constexpr char kTestStationPasswordField[] = "sta_password";
inline constexpr char kTestNtpHostField[] = "ntp_host";
inline constexpr char kTestDestinationField[] = "dest_url";

// The values the page submitted for one run. Nothing here is persisted.
struct ConnectivityTestRequest {
    espidfcpp::StationConfig station{};
    utility::static_string<kMaxNtpHostLength> ntp_host{kDefaultNtpHost};
    utility::static_string<kMaxDestinationLength> destination{
        kDefaultDestination};
};

// Reads the four test fields, rejecting anything missing, duplicated,
// unknown, truncated, or outside the configuration rules. An empty station
// SSID is valid (the run then completes with everything untested); an empty
// station password is valid for an open network.
[[nodiscard]] std::optional<ConnectivityTestRequest> parse_test_request(
    espidfcpp::HttpRequest const& request) noexcept;

// Writes the result snapshot as the JSON the page polls. Numbers and state
// names only, so no escaping is needed.
template<std::size_t Capacity>
void write_operational_json(OperationalData const& data,
                            utility::static_string<Capacity>& out) noexcept
{
    auto append_state = [&out](TestState state) noexcept {
        switch (state) {
            case TestState::untested:
                out += "untested";
                return;
            case TestState::running:
                out += "running";
                return;
            case TestState::success:
                out += "success";
                return;
            case TestState::failure:
                out += "failure";
                return;
        }
    };

    out += R"json({"run":)json";
    utility::append_uint(out, data.run);
    out += R"json(,"running":)json";
    out += data.phase == TestPhase::running ? "true" : "false";

    out += R"json(,"station":{"state":")json";
    append_state(data.station.state);
    out += R"json(","ip":")json";
    out += data.station.ip.c_str();
    out += R"json(","rssi":)json";
    utility::append_int(out, data.station.received_signal_strength_indicator);
    out += R"json(,"reason":)json";
    utility::append_uint(out, data.station.disconnect_reason);
    out += R"json(,"reason_text":")json";
    std::string_view const reason_text =
        station_reason_text(data.station.disconnect_reason);
    out.append(reason_text.data(), reason_text.size());
    out += '"';
    out += '}';

    out += R"json(,"ntp":{"state":")json";
    append_state(data.ntp.state);
    out += R"json(","epoch":)json";
    utility::append_uint(out, data.ntp.epoch);
    out += '}';

    out += R"json(,"destination":{"state":")json";
    append_state(data.destination.state);
    out += R"json(","failure":")json";
    switch (data.destination.failure) {
        case DestinationFailure::none:
            out += "none";
            break;
        case DestinationFailure::not_configured:
            out += "not_configured";
            break;
        case DestinationFailure::connectivity:
            out += "connectivity";
            break;
        case DestinationFailure::api:
            out += "api";
            break;
    }
    out += R"json(","http_status":)json";
    utility::append_uint(out, data.destination.http_status);
    out += R"json(},"latest":)json";
    if (data.destination.latest_tag.empty()) {
        out += "null";
    } else {
        out += '"';
        out += data.destination.latest_tag.c_str();
        out += '"';
    }
    out += R"json(,"available":)json";
    out += data.destination.update_available ? "true" : "false";
    out += '}';
}

// Per-stage time budget (see the plan).
inline constexpr std::uint32_t kStationReadyTimeoutMs = 15'000;
inline constexpr std::uint32_t kNtpAttempts = 2;
inline constexpr std::chrono::milliseconds kNtpAttemptTimeout{5'000};
inline constexpr std::chrono::milliseconds kDestinationTimeout{10'000};

// Monotonic milliseconds for the job's deadlines. Wraps safely with the
// unsigned comparison used here.
[[nodiscard]] inline std::uint32_t monotonic_ms() noexcept
{
    return static_cast<std::uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

// Drives one run. `start()` resets the shared snapshot atomically; `step()`
// advances at most one stage, and `cancel()` stops without touching the
// snapshot (Configure mode is rebooting).
template<typename Radio, typename Ntp, typename Http>
class ConnectivityTest {
  public:
    enum class StartResult : std::uint8_t { started = 0, busy };

    ConnectivityTest(
        Radio& radio, Ntp& ntp, Http& http, OperationalDataLock& data,
        std::string_view current_version = kFirmwareVersion) noexcept
        : radio_(radio),
          ntp_(ntp),
          http_(http),
          data_(data),
          current_version_(current_version)
    {
    }

    ConnectivityTest(ConnectivityTest const&) = delete;
    ConnectivityTest(ConnectivityTest&&) = delete;
    ~ConnectivityTest() = default;
    ConnectivityTest& operator=(ConnectivityTest const&) = delete;
    ConnectivityTest& operator=(ConnectivityTest&&) = delete;

    [[nodiscard]] StartResult start(ConnectivityTestRequest const& request,
                                    std::uint32_t now_ms) noexcept
    {
        // Claim the job before publishing the request. `starting` is visible
        // to the step task, which then waits for the request and stage.
        Stage expected = stage_.load(std::memory_order_acquire);
        for (;;) {
            if (expected != Stage::idle && expected != Stage::done) {
                return StartResult::busy;
            }
            if (stage_.compare_exchange_weak(expected, Stage::starting,
                                             std::memory_order_acq_rel)) {
                break;
            }
        }

        request_ = request;
        station_applied_ = false;
        ntp_attempts_ = 0;
        data_.overwrite([&request](auto& snapshot) {
            snapshot.model.start_run();
            if (!request.station.ssid.empty()) {
                snapshot.model.station.state = TestState::running;
            }
        });

        if (request.station.ssid.empty()) {
            // Nothing to test: the run completes with every stage untested.
            data_.overwrite([now_ms](auto& snapshot) {
                snapshot.model.finish_run(now_ms);
            });
            stage_.store(Stage::done, std::memory_order_release);
            return StartResult::started;
        }

        station_deadline_ms_ = now_ms + kStationReadyTimeoutMs;
        stage_.store(Stage::station, std::memory_order_release);
        return StartResult::started;
    }

    void step(std::uint32_t now_ms) noexcept
    {
        switch (stage_.load(std::memory_order_acquire)) {
            case Stage::idle:
            case Stage::starting:
            case Stage::done:
                return;
            case Stage::station:
                step_station(now_ms);
                return;
            case Stage::ntp:
                step_ntp(now_ms);
                return;
            case Stage::destination:
                step_destination(now_ms);
                return;
        }
    }

    void cancel() noexcept
    {
        stage_.store(Stage::done, std::memory_order_release);
    }

    [[nodiscard]] bool running() const noexcept
    {
        Stage const stage = stage_.load(std::memory_order_acquire);
        return stage != Stage::idle && stage != Stage::done;
    }

    [[nodiscard]] OperationalData snapshot() const noexcept
    {
        return data_.read().model;
    }

  private:
    enum class Stage : std::uint8_t {
        idle = 0,
        starting,
        station,
        ntp,
        destination,
        done,
    };

    void step_station(std::uint32_t now_ms) noexcept
    {
        if (!station_applied_) {
            station_applied_ = true;
            if (radio_.reconfigure_station(request_.station) != ESP_OK) {
                fail_station(0, now_ms);
                return;
            }
        }
        espidfcpp::StationSnapshot const link = radio_.station_snapshot();
        if (link.status == espidfcpp::StationStatus::connected) {
            data_.overwrite([&link](auto& snapshot) {
                snapshot.model.station.state = TestState::success;
                snapshot.model.station.ip = link.ip;
                snapshot.model.station.received_signal_strength_indicator =
                    link.received_signal_strength_indicator;
                snapshot.model.ntp.state = TestState::running;
            });
            stage_.store(Stage::ntp, std::memory_order_release);
            return;
        }
        if (static_cast<std::int32_t>(now_ms - station_deadline_ms_) >= 0) {
            fail_station(link.disconnect_reason, now_ms);
        }
    }

    void step_ntp(std::uint32_t now_ms) noexcept
    {
        auto const result =
            ntp_.sync(request_.ntp_host.c_str(), kNtpAttemptTimeout);
        if (result.has_value()) {
            data_.overwrite([&result](auto& snapshot) {
                snapshot.model.ntp.state = TestState::success;
                snapshot.model.ntp.epoch = *result;
                snapshot.model.destination.state = TestState::running;
            });
            stage_.store(Stage::destination, std::memory_order_release);
            return;
        }
        ++ntp_attempts_;
        if (ntp_attempts_ < kNtpAttempts) {
            return;
        }
        finish_with(now_ms, [](auto& snapshot) {
            snapshot.model.ntp.state = TestState::failure;
        });
    }

    [[nodiscard]] bool destination_configured() const noexcept
    {
        const std::string_view destination(request_.destination.c_str(),
                                           request_.destination.size());
        return !destination.empty() && destination != kDefaultDestination;
    }

    void step_destination(std::uint32_t now_ms) noexcept
    {
        if (!destination_configured()) {
            finish_with(now_ms, [](auto& snapshot) {
                snapshot.model.destination.state = TestState::failure;
                snapshot.model.destination.failure =
                    DestinationFailure::not_configured;
            });
            return;
        }

        auto const result =
            http_.probe(request_.destination.c_str(), kDestinationTimeout);
        finish_with(now_ms, [&result, this](auto& snapshot) {
            auto& destination = snapshot.model.destination;

            if (!result.has_value()) {
                destination.state = TestState::failure;
                if (auto const* transport =
                        std::get_if<espidfcpp::HttpTransportError>(
                            &result.error())) {
                    destination.http_status = 0;
                    destination.failure = DestinationFailure::connectivity;
                } else {
                    auto const& status =
                        std::get<espidfcpp::HttpStatusError>(result.error());
                    destination.http_status =
                        static_cast<std::uint16_t>(status.response.http_status);
                    destination.failure = DestinationFailure::api;
                }
                return;
            }

            destination.http_status =
                static_cast<std::uint16_t>(result->http_status);
            const ReceiverResponse receiver = parse_receiver_response(*result);
            if (receiver.outcome == ReceiverOutcome::ok) {
                destination.state = TestState::success;
                destination.failure = DestinationFailure::none;
                if (!receiver.latest_tag.empty()) {
                    destination.latest_tag = receiver.latest_tag;
                    destination.update_available =
                        is_update_available(receiver, current_version_);
                }
            } else {
                destination.state = TestState::failure;
                destination.failure = DestinationFailure::api;
            }
        });
    }

    void fail_station(std::uint8_t reason, std::uint32_t now_ms) noexcept
    {
        finish_with(now_ms, [reason](auto& snapshot) {
            snapshot.model.station.state = TestState::failure;
            snapshot.model.station.disconnect_reason = reason;
        });
    }

    template<typename Update>
    void finish_with(std::uint32_t now_ms, Update&& update) noexcept
    {
        data_.overwrite([&update, now_ms](auto& snapshot) {
            update(snapshot);
            snapshot.model.finish_run(now_ms);
        });
        stage_.store(Stage::done, std::memory_order_release);
    }

    Radio& radio_;
    Ntp& ntp_;
    Http& http_;
    OperationalDataLock& data_;
    // Borrowed for the object's lifetime; callers pass a static version text.
    std::string_view current_version_;

    ConnectivityTestRequest request_{};
    std::atomic<Stage> stage_{Stage::idle};
    std::uint32_t station_deadline_ms_ = 0;
    std::uint32_t ntp_attempts_ = 0;
    bool station_applied_ = false;
};

}  // namespace thermo::logic
