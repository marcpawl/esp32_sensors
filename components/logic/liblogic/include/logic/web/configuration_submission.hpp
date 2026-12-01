// Applies a posted configuration form to a candidate configuration (§5.1.1).
//
// Part of the `liblogic` component: the page posts only the fields the user
// changed, so the server starts from the current configuration and merges the
// submitted values. Parsing and merging are pure (the request is already
// parsed by `espidfcpp::HttpServer`), which keeps the "validate before
// persist" rule host-testable.
#pragma once

// NOLINTBEGIN
#pragma GCC diagnostic push  // NOLINT(ignored diagnostics)
#pragma GCC diagnostic pop
// NOLINTEND

#include <cstdint>

#include "espidfcpp/http_server_types.hpp"
#include "logic/configuration_data.hpp"
#include "logic/configuration_validation.hpp"

namespace thermo::logic::configuration_submission {

// Why a submission cannot be persisted.
enum class SubmissionStatus : std::uint8_t {
    // The merged candidate is valid; write it to NVS.
    kOk,
    // A field is missing a usable value or violates a rule. Re-render the form
    // with `errors`; do not write NVS.
    kInvalid,
    // The request itself is unusable (truncated, unknown field, duplicate
    // field). Re-render the form; do not write NVS.
    kMalformed,
};

struct ConfigurationSubmission {
    SubmissionStatus status = SubmissionStatus::kMalformed;
    // The current configuration with the submitted fields applied. The handler
    // renders this on failure, so the user sees what they typed.
    ConfigurationData candidate{};
    // One message per rejected field. Empty for `kMalformed`.
    ConfigurationErrors errors{};
    // The fields the request posted (the page posts only changed fields). The
    // save path writes only these NVS keys; a missing field keeps its stored
    // value.
    ConfigurationFields changed_fields{};

    [[nodiscard]] bool ok() const noexcept
    {
        return status == SubmissionStatus::kOk;
    }
};

// Merges the fields in `request` onto `current` and validates the result.
//
// A missing field keeps the current value. An unknown name, a duplicate name,
// or `request.fields_truncated` rejects the whole request as `kMalformed`.
// Values that cannot be represented or parsed are reported as field errors and
// leave that field unchanged.
[[nodiscard]] ConfigurationSubmission apply_submission(
    ConfigurationData const& current,
    espidfcpp::HttpRequest const& request) noexcept;

}  // namespace thermo::logic::configuration_submission
