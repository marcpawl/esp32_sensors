// HTTP handlers for the configuration page (§5.1.1, §6).
//
// Thin glue over the tested page renderer, submission merger, and NVS writer.
// No allocation: the response goes into the server's fixed body buffer.
#include "logic/web/configuration_web.hpp"

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include "logic/configuration_data.hpp"
#include "logic/configuration_validation.hpp"
#include "logic/web/configuration_page.hpp"
#include "logic/web/configuration_submission.hpp"

namespace thermo::logic::web {

ConfigurationWeb* ConfigurationWeb::active_ = nullptr;

ConfigurationWeb::ConfigurationWeb(ConfigurationServer& server,
                                   ConfigurationData& data) noexcept
    : data_(data)
{
    active_ = this;
    // `/config` first: the root route matches every path.
    (void)server.register_route("/config", submit_handler);
    (void)server.register_route("/", form_handler);
}

ConfigurationWeb::~ConfigurationWeb() noexcept
{
    if (active_ == this) {
        active_ = nullptr;
    }
}

[[nodiscard]] espidfcpp::HttpResponse ConfigurationWeb::form_handler(
    Context& ctx) noexcept
{
    if (active_ == nullptr) {
        return {.status = espidfcpp::HttpStatus::kServiceUnavailable,
                .content_type = "text/plain"};
    }
    if (ctx.request.method != espidfcpp::HttpMethod::kGet) {
        return {.status = espidfcpp::HttpStatus::kMethodNotAllowed,
                .content_type = "text/plain"};
    }
    // The root route is a catch-all prefix, so reject paths it should not
    // serve. `/` normalizes to the empty path.
    if (!ctx.request.uri.empty()) {
        return {.status = espidfcpp::HttpStatus::kNotFound,
                .content_type = "text/plain"};
    }

    configuration_page::render_form(active_->data_, ConfigurationErrors{},
                                    ctx.body);
    return {.status = espidfcpp::HttpStatus::kOk,
            .content_type = "text/html",
            .no_cache = true};
}

[[nodiscard]] espidfcpp::HttpResponse ConfigurationWeb::submit_handler(
    Context& ctx) noexcept
{
    if (active_ == nullptr) {
        return {.status = espidfcpp::HttpStatus::kServiceUnavailable,
                .content_type = "text/plain"};
    }
    if (ctx.request.method != espidfcpp::HttpMethod::kPost) {
        return {.status = espidfcpp::HttpStatus::kMethodNotAllowed,
                .content_type = "text/plain"};
    }
    if (ctx.request.uri != "/config") {
        return {.status = espidfcpp::HttpStatus::kNotFound,
                .content_type = "text/plain"};
    }

    const auto submission =
        configuration_submission::apply_submission(active_->data_, ctx.request);
    if (submission.status != configuration_submission::SubmissionStatus::kOk) {
        // Re-render the form with the submitted values and per-field errors;
        // NVS is untouched.
        configuration_page::render_form(submission.candidate, submission.errors,
                                        ctx.body);
        return {.status = espidfcpp::HttpStatus::kBadRequest,
                .content_type = "text/html",
                .no_cache = true};
    }

    // Write only the fields the page posted, so unchanged keys keep their
    // stored values, then publish the candidate and ask for a reboot.
    write_configuration_fields(submission.candidate, submission.changed_fields);
    active_->data_ = submission.candidate;
    active_->reboot_requested_ = true;

    configuration_page::render_saved(ctx.body);
    return {.status = espidfcpp::HttpStatus::kOk,
            .content_type = "text/html",
            .no_cache = true};
}

}  // namespace thermo::logic::web
