// HTTP handlers for the configuration page (§5.1.1, §6).
//
// Part of the `liblogic` component. Keeping the routes and their handlers here
// leaves `Application` with the mode workflow only; the page itself is rendered
// by `logic/web/configuration_page.hpp` and the posted form is merged by
// `logic/web/configuration_submission.hpp`.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>
#include <expected>

#include "espidfcpp/ds18b20.hpp"
#include "espidfcpp/handle.hpp"
#include "espidfcpp/http_client.hpp"
#include "espidfcpp/http_server.hpp"
#include "espidfcpp/ntp_client.hpp"
#include "espidfcpp/task.hpp"
#include "espidfcpp/wifi.hpp"
#include "logic/configuration_data.hpp"
#include "logic/connectivity_test.hpp"
#include "logic/operational_data.hpp"
#include "logic/ota_update.hpp"
#include "logic/web/configuration_page.hpp"

namespace thermo::logic::web {

using ConfigurationServer =
    espidfcpp::HttpServer<configuration_page::kPageCapacity>;

// Adapts the chip OTA engine to the manual-update state machine.
struct ChipOtaApplier {
    [[nodiscard]] OtaResult operator()(char const* url) noexcept;
};

// Serves `GET /`, `POST /config`, the cacheable `GET /config.js` script, the
// connectivity-test endpoints `POST /test` and `GET /test`, and the manual
// update endpoints `POST /update` and `GET /update`.
//
// The HTTP server calls plain function pointers with no user context (the
// firmware handles one request at a time), so one instance is active at once
// and the handlers reach it through `active_`. Configure mode owns the
// instance for its whole lifetime.
class ConfigurationWeb {
  public:
    // Registers the routes on `server`, which must be stopped, and binds them
    // to `data`, `radio`, and `sensors`. The root route is a catch-all
    // prefix, so it is registered last. `sensors` is the board's 1-Wire bus,
    // scanned on each page load; the board outlives this object in Configure
    // mode, and the HTTP server's one-request-at-a-time handling serializes
    // the scans (the bus driver is not thread-safe).
    ConfigurationWeb(ConfigurationServer& server, ConfigurationData& data,
                     espidfcpp::WifiRadio& radio,
                     espidfcpp::Ds18b20& sensors) noexcept;
    ConfigurationWeb(ConfigurationWeb const&) = delete;
    ConfigurationWeb(ConfigurationWeb&&) = delete;
    ~ConfigurationWeb() noexcept;
    ConfigurationWeb& operator=(ConfigurationWeb const&) = delete;
    ConfigurationWeb& operator=(ConfigurationWeb&&) = delete;

    // True once a valid POST has been persisted; the caller reboots so the new
    // configuration takes effect.
    [[nodiscard]] bool reboot_requested() const noexcept
    {
        return reboot_requested_;
    }

    // Stops a running connectivity test. Configure mode calls this before
    // every reboot so the test task does not keep driving the radio and
    // probes during reboot()'s two-second settle delay. The reset itself
    // clears every result; nothing survives it.
    void cancel_test() noexcept { connectivity_test_.cancel(); }

  private:
    using Context =
        espidfcpp::HttpHandlerContext<configuration_page::kPageCapacity>;

    // GET / — render the current configuration.
    [[nodiscard]] static espidfcpp::HttpResponse form_handler(
        Context& ctx) noexcept;
    // POST /config — merge, validate, persist the posted fields.
    [[nodiscard]] static espidfcpp::HttpResponse submit_handler(
        Context& ctx) noexcept;
    // GET /config.js — the cacheable page script.
    [[nodiscard]] static espidfcpp::HttpResponse script_handler(
        Context& ctx) noexcept;
    // GET /test — the result snapshot; POST /test — start a run.
    [[nodiscard]] static espidfcpp::HttpResponse test_handler(
        Context& ctx) noexcept;
    // GET /update — the manual update status; POST /update — start it.
    [[nodiscard]] static espidfcpp::HttpResponse update_handler(
        Context& ctx) noexcept;

    // Chip-only: advances a running test until it finishes.
    static void test_task_entry(void* arg) noexcept;

    // Scans the 1-Wire bus, merges the result into the saved sensor
    // mappings exactly as the boot scan does, and persists the
    // mappings when they changed. Returns the scan so the caller can
    // render statuses and temperatures from the same readings, or surface a
    // bus error without changing the mappings.
    [[nodiscard]] std::expected<espidfcpp::Ds18b20Readings,
                                espidfcpp::Ds18b20Error>
    scan_and_merge_sensors() noexcept;

    // Advances the render counter and returns the new number: the
    // sequence of the page about to be served, shown on the page
    // and written to the log for the same response.
    [[nodiscard]] std::uint32_t next_render_sequence() noexcept;

    static ConfigurationWeb* active_;

    ConfigurationData& data_;
    espidfcpp::Ds18b20& sensors_;
    espidfcpp::NtpClient ntp_client_{};
    espidfcpp::HttpClient http_client_{};
    OperationalDataLock operational_data_{};
    ConnectivityTest<espidfcpp::WifiRadio, espidfcpp::NtpClient,
                     espidfcpp::HttpClient>
        connectivity_test_;
    ManualOtaUpdate<ChipOtaApplier> manual_update_;
    espidfcpp::UniqueTaskHandle test_task_{};
    bool reboot_requested_ = false;
    // Counts full page renders (form and saved) over this object's
    // lifetime, so each served page can be identified in the log.
    // A plain counter suffices: the HTTP server handles requests
    // one at a time on its single task, serialising every handler.
    // If dispatch ever parallelises, `data_` and `sensors_` need
    // serialising first; an atomic here alone would not make this
    // class safe.
    std::uint32_t render_sequence_ = 0;
};

}  // namespace thermo::logic::web
