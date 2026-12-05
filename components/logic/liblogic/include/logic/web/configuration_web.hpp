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

#include "espidfcpp/http_server.hpp"
#include "logic/configuration_data.hpp"
#include "logic/web/configuration_page.hpp"

namespace thermo::logic::web {

using ConfigurationServer =
    espidfcpp::HttpServer<configuration_page::kPageCapacity>;

// Serves `GET /`, `POST /config`, and the cacheable `GET /config.js` script.
//
// The HTTP server calls plain function pointers with no user context (the
// firmware handles one request at a time), so one instance is active at once
// and the handlers reach it through `active_`. Configure mode owns the
// instance for its whole lifetime.
class ConfigurationWeb {
  public:
    // Registers "/config" (POST), "/config.js" (GET), and "/" (GET) on
    // `server`, which must be stopped, and binds them to `data`. The root route
    // is a catch-all prefix, so it is registered last.
    ConfigurationWeb(ConfigurationServer& server,
                     ConfigurationData& data) noexcept;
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

    static ConfigurationWeb* active_;

    ConfigurationData& data_;
    bool reboot_requested_ = false;
};

}  // namespace thermo::logic::web
