# Configurable polling interval — `interval_s`

## Goal and core decision

**Goal:** Expose the existing `interval_s` polling setting on the configuration
page so each deployment can choose its Run-mode wake/upload cadence, while
keeping validation authoritative on the server.

**Core decision:** Store the choice as a `uint32` number of seconds in
`ConfigurationData` / NVS key `interval_s`, defaulting to `3600`. The web page
presents it as a closed `<select>` choice box in its own fieldset with exactly
these human-readable options and no free-text entry:

- 10 minutes → `600`
- 15 minutes → `900`
- 20 minutes → `1200`
- 30 minutes → `1800`
- 1 hour → `3600`
- 2 hours → `7200`
- 4 hours → `14400`
- 6 hours → `21600`
- 8 hours → `28800`
- 1 day → `86400`

The server validates the posted value against that exact allowed set. Any other
value (a tampered POST or an invalid persisted NVS value) is rejected with an
inline field error and no NVS write, or falls back to `3600` for stored data.
`Application::run_state()` passes the configured seconds to
`espidfcpp::deep_sleep()`.

## Buckets

Follow `.opencode/skills/plan_execution/SKILL.md` to implement these buckets
one at a time.

- [x] **Bucket 1 — Data model, validation, NVS, and submission parsing**

  - In `components/logic/liblogic/include/logic/configuration_data.hpp`, add
    shared constants so the configuration path cannot drift:
    - A `PollIntervalChoice` struct holding `std::uint32_t seconds` and
      `std::string_view label`.
    - `kPollIntervalChoices`, an
      `inline constexpr std::array<PollIntervalChoice, 10>` holding the ten
      choices in the order and labels listed in the brief.
    - `kDefaultPollIntervalSeconds`, an `inline constexpr std::uint32_t`
      equal to `3600`.
    - A `[[nodiscard]] constexpr bool` predicate
      `is_valid_poll_interval(std::uint32_t)` returning true only for the ten
      `seconds` values.
    - `std::uint32_t poll_interval_seconds{kDefaultPollIntervalSeconds};` in
      `ConfigurationData::Connectivity` (the existing `connectivity_` member).
    - `ConfigurationField::kPollInterval` after `kDestination` and before
      `kSensorNames`; raise `kConfigurationFieldCount` from 15 to 16.
  - In `components/logic/liblogic/src/configuration_data.cpp`:
    - Add the NVS key `constexpr char kPollInterval[] = "interval_s";`.
    - In `read_configuration_data()`, read it as `std::uint32_t` with default
      `kDefaultPollIntervalSeconds`. If the stored value fails
      `is_valid_poll_interval()`, log a warning and use the default.
    - In `write_configuration_fields()`, add the
      `ConfigurationField::kPollInterval` case writing the uint32 field.
  - In
    `components/logic/liblogic/include/logic/configuration_validation.hpp`:
    - Add `kPollIntervalMessage` (for example, `"Polling interval must be one
      of the allowed choices"`).
    - In `validate_configuration()`, reject values where
      `!is_valid_poll_interval(data.connectivity_.poll_interval_seconds)`
      under `ConfigurationField::kPollInterval`.
  - In `components/logic/liblogic/include/logic/web/configuration_page.hpp`:
    - Add `"interval_s"` at the matching position in `detail::kFieldNames`
      (after `"dest_url"`, before `"sensor_names"`), so the renderer and
      submission parser share the field name. Rendering is Bucket 2.
  - In `components/logic/liblogic/src/web/configuration_submission.cpp`:
    - In `apply_value()`, handle `ConfigurationField::kPollInterval`: parse
      the posted text with `espidfcpp::parse_int<std::uint32_t>`. If parsing
      fails (not an unsigned decimal integer, or overflow), add
      `kPollIntervalMessage` and leave the current value unchanged. If parsing
      succeeds, assign the parsed value to the candidate; validation then
      rejects any value outside the allowed set, so the submission fails with
      an inline error and no NVS write.
    - Add `kPollInterval` to the non-text switch arms in `apply_text()`.
  - Extend tests:
    - `test_configuration_data.cpp`:
      - Fresh namespace defaults to `3600`.
      - A valid choice (for example `14400`) round-trips.
      - A directly seeded invalid NVS value (for example `123`) reads back as
        `3600`.
      - A partial write of `kPollInterval` writes only `interval_s`.
    - `test_configuration_validation.cpp`:
      - Every one of the ten choices passes.
      - Out-of-set values (for example `0` or `86401`) are rejected under
        `kPollInterval`.
    - `test/web/test_configuration_submission.cpp`:
      - Every allowed value is accepted and marks `kPollInterval` changed.
      - An absent field keeps the current value.
      - Values that fail to parse or fall outside the allowed set produce an
        inline `kPollInterval` error and do not report `kOk`.
      - `same_config()` compares the new field.
  - Done when this passes:
    `./scripts/dev.py test-linux components/logic/tests/liblogictestcases`

- [x] **Bucket 2 — Page choice box and changed-field script**

  - In `components/logic/liblogic/src/web/configuration_page.cpp`:
    - Add a polling section renderer and call it from `render_form()` as its
      own `<fieldset>` with `<legend>Polling</legend>`, placed after the
      Connectivity fieldset and before the Temperature sensors fieldset.
    - Render a closed choice box:
      `<label for="interval_s">Polling interval</label>` followed by
      `<select id="interval_s" name="interval_s">`.
    - Emit one `<option value="<seconds>">` per `kPollIntervalChoices` entry
      using the entry's `label`. Mark the option whose `seconds` equals
      `data.connectivity_.poll_interval_seconds` as `selected`. If no choice
      matches, mark the `1 hour` (`3600`) option as `selected`.
    - Emit the inline field error for `ConfigurationField::kPollInterval` after
      the select.
    - Update `kScript` so a `<select>` is treated like a checkbox when
      collecting changed fields. `HTMLSelectElement` does not provide
      `defaultValue`, so:
      - read a select's initial value from its `option[selected]` element
        (falling back to its first option);
      - compare that value with `field.value`;
      - include the hidden input when changed.
    - Keep the other input types unchanged. The script version hash updates
      automatically from the new script contents.
  - Extend the page tests in
    `components/logic/tests/liblogictestcases/test/web/test_configuration_page.cpp`:
    - Assert the Polling fieldset and `select` with `name="interval_s"` and
      `id="interval_s"` are rendered.
    - Assert all ten option values and labels are present, and no raw
      type-able number input for `interval_s` exists.
    - Assert the configured value is the selected option for a non-default
      choice, and the default `3600` / `1 hour` option is selected for default
      data or an unmatched value.
    - Assert a `kPollInterval` error is rendered inline with
      `class="error" role="alert"`.
    - Assert the script contains the select changed-field handling and that the
      existing round-trip field-name test still covers the new field.
  - Done when this passes, and the page still fits under `Page::capacity()`
    with maximum-length fields:
    `./scripts/dev.py test-linux components/logic/tests/liblogictestcases`

- [ ] **Bucket 3 — Apply the configured interval in Run mode**

  - In `components/logic/liblogic/src/application.cpp`, replace
    `espidfcpp::deep_sleep(std::chrono::seconds{3600});` in
    `Application::run_state()` with a duration built from the loaded
    configuration:
    `espidfcpp::deep_sleep(std::chrono::seconds{configuration_data_.connectivity_.poll_interval_seconds});`.
    No other Run-mode behaviour changes.
  - Update the explanatory comment if one is added; do not leave a stale
    hardcoded `3600` sleep in `run_state()`.
  - Done when the check below reports no match, the firmware and host builds
    succeed through the two `build` commands, and warnings remain errors:
    - `rg -n "deep_sleep\\(std::chrono::seconds\\{3600" components/logic/liblogic/src/application.cpp`
    - `./scripts/dev.py build mcgowan`
    - `./scripts/dev.py build components/logic/tests/liblogictestcases`

- [ ] **Bucket 4 — Documentation**

  - Update `doc/Specification.md`:
    - In §5.1.1, replace the "Data Collection Interval" row's open-ended
      `> 0` rule with the fixed ten-choice control, its user-facing labels,
      and default `1 hour` / `3600 s`.
    - In §5.2, note beside `interval_s` that only the ten allowed values are
      persisted/accepted, with default `3600` and fallback to `3600` for an
      invalid stored value.
    - Keep §10's power-budget assumption at the default `3600 s` unless a
      separate change says otherwise.
  - Done when the Markdown follows the repository markdown rules and matches
    the implemented behaviour.

## Deviations
