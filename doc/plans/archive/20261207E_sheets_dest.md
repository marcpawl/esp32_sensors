# Sheets-only destination and real connectivity test

## Goal and core decision

- **Goal:** Let a user reliably configure the real Google Sheets receiver URL
  so the config test proves RUN can later POST readings to it, and make paste
  mistakes obvious.
- **Core decision:** Destination is Sheets-only (an Apps Script web-app
  `https://script.google.com/.../exec` URL). On Test or Save, the browser trims
  everything from `?` onward and uses/saves the trimmed value (browser-side
  only; a messy URL that reaches NVS is acceptable). The destination test
  follows the redirect and passes only when the final response has HTTP status
  200 and body `{"ok":true}` (per `doc/spreadsheet.md`). The page distinguishes
  three outcomes: connectivity/transport failure, API/response failure, and
  "not configured". Scope: config destination + test only (RUN upload is
  later).

## Confirmed decisions

- **Sheets-only URL:** a non-empty destination must be an
  `https://script.google.com/.../exec` URL (host `script.google.com`, path
  ending in `/exec`). Spreadsheet page URLs (`docs.google.com/...`) and generic
  https URLs are rejected.
- **Default destination:** the shipped default is the placeholder
  `https://script.google.com/macros/s/DEPLOYMENT_ID/exec`. This exact value is
  treated as "not configured" by the test (not probed), and an empty
  destination is also "not configured".
- **Save rule:** an empty destination is allowed to save. A non-empty
  destination must match the Sheets-only URL rule above.
- **Trim rule:** the browser drops `?` and everything after it on Test and on
  Save. Trimming is browser-side only; no server-side normalization of the
  stored value.
- **Success/failure rule:** follow the redirect, then require final HTTP
  status 200 and body `{"ok":true}`. A completed response that is non-200 or
  whose body is not `{"ok":true}` is an API failure (this includes Apps
  Script's HTTP 200 HTML error/login pages). A request that never completes
  (DNS/TLS/timeout) is a connectivity failure. Empty or the placeholder
  default destination reports "not configured" without probing.
- **Verification:** host suites plus an on-target suite run and a manual
  on-device check. An automated on-target network test against a real receiver
  is out of scope and tracked in issue #248 (credential storage TBD).

## Context (for implementation)

- Current destination is a generic `https://` URL stored as
  `ConfigurationData::Connectivity::destination`
  (`components/logic/liblogic/include/logic/configuration_data.hpp`, default
  `https://drive.google.com`). It is validated by `detail::valid_destination()`
  in `components/logic/liblogic/include/logic/configuration_validation.hpp`
  (message `kDestinationMessage`). The form field name is `dest_url`
  (`configuration_page.hpp` / `configuration_page.cpp`).
- The config page JS (`components/logic/liblogic/src/web/configuration_page.cpp`,
  `kScript`) posts the test to `/test` and submits changed fields to `/config`;
  it currently sends `dest_url` as-is.
- The connectivity test (`components/logic/liblogic/include/logic/connectivity_test.hpp`,
  `connectivity_test.cpp`) parses/validates the request (including destination)
  and probes it with `espidfcpp::HttpClient::probe()`
  (`components/espidfcpp/libespidfcpp/src/http_client.cpp`). The probe does a
  GET with `disable_auto_redirect = true` and returns only the HTTP status (any
  completed exchange counts). The test records success/failure + `http_status`
  in `OperationalData::DestinationTestResult`
  (`components/logic/liblogic/include/logic/operational_data.hpp`).
- The web UI renders the destination result in `configuration_page.cpp` JS
  (`renderTest`), and the JSON writer is `write_operational_json()` in
  `connectivity_test.hpp`. `configuration_web.cpp` serves `/test`.
- `doc/spreadsheet.md` defines the receiver contract. GET verifies reachability
  and returns JSON `{"ok":true}`. A successful request is answered with a 302 to
  `script.googleusercontent.com`, and the JSON body is on that redirect target.
  Apps Script cannot set an error status: a rejected request returns HTTP 200
  with an HTML page, so the body is the reliable success signal.
- This work is firmware/config UI only; RUN-mode upload is not implemented yet.

## Buckets

- [x] **1. Sheets-only destination validation and default**
  - **Work:** Make destination validation Sheets-only. Accept an empty
    destination (means "not configured") and a non-empty destination only when
    it is an `https://script.google.com/.../exec` URL. Reject:
    - spreadsheet page URLs (`docs.google.com/...`),
    - generic https URLs, and
    - non-`/exec` URLs.
    Change `kDefaultDestination` to the placeholder
    `https://script.google.com/macros/s/DEPLOYMENT_ID/exec` and update
    `kDestinationMessage` and any UI copy that implies a generic URL.
    Update/extend host tests (validation, submission, config data defaults,
    config page rendering as needed).
  - **Definition of done:** empty destination saves; a clean
    `https://script.google.com/macros/s/<id>/exec` URL saves;
    `docs.google.com/spreadsheets/...` and non-`/exec`/non-script URLs are
    rejected with the new message; the default is the placeholder; existing
    tests are updated; `./scripts/dev.py test-linux unit-tests/unit-tests-linux`
    passes.

- [x] **2. Browser trims destination on Test and Save**
  - **Work:** In the config-page script (`kScript` in
    `configuration_page.cpp`), trim the destination field value when Test is
    clicked and when Save is submitted. Drop `?` and everything after it
    (removing query and fragment). Replace the field value with the trimmed
    value before building the `/test` request and before the changed-field
    comparison that builds the `/config` save. Trimming is browser-side only;
    no server-side normalization. Keep the trim simple (drop from the first
    `?` onward), per the confirmed decision.
  - **Definition of done:** a pasted `.../exec?x=1#gid=0` becomes `.../exec`
    for both Test and Save; the value posted to `/config` is the trimmed form
    (assert the Save path, not only Test); page script tests/rendered
    expectations are updated;
    `./scripts/dev.py test-linux unit-tests/unit-tests-linux` passes.

- [x] **3. Destination test verifies status + `{"ok":true}` and reports
  not-configured / connectivity / API outcomes**
  - **Work:** Make the destination probe confirm the receiver contract from
    `doc/spreadsheet.md`: follow redirects and read the response body. Succeed
    only when the final response has HTTP status 200 and body `{"ok":true}`.
    Classify the outcome as:
    - not configured — destination is empty or the placeholder default; do not
      probe;
    - connectivity failure — the request never completes (DNS/TLS/timeout);
    - API failure — a completed response that is non-200 or whose body is not
      `{"ok":true}` (including Apps Script's HTTP 200 HTML error/login pages).
    Plumb the outcome through `OperationalData` / JSON / connectivity test
    logic and render it on the config page, showing the HTTP status as detail
    when available. Update the `HttpClient`/probe interface as needed; keep it
    bounded/timeout-limited and allocation-free (fixed-capacity body buffer).
  - **Definition of done:** empty/placeholder destination reports "not
    configured" without a probe; transport errors report connectivity failure;
    a completed response that is non-200 or not `{"ok":true}` reports API
    failure (with HTTP status shown); a valid 200 + `{"ok":true}` response
    after redirect reports success; host tests cover all four outcomes;
    `./scripts/dev.py test-linux unit-tests/unit-tests-linux` and
    `./scripts/dev.py format-check` pass; the on-target suite builds and runs
    via `./scripts/dev.py test-esp32 unit-tests/unit-tests-esp32`; a manual
    on-device check against the real receiver is recorded in the PR.

## Out of scope

- Automated on-target network test against a real receiver — issue #248
  (credential storage TBD).
- RUN-mode upload using the configured destination (later work).

## Deviations

- **Bucket 1 — validation tolerance:** The bucket said a non-empty destination
  must be an `https://script.google.com/.../exec` URL. The implementation
  accepts an optional `?`/`#` suffix after `/exec` (the path must still end in
  `/exec` once the suffix is removed). Why: the browser trims on save, but a
  messy value already in NVS must not block saving an unrelated field, which
  the agreed brief explicitly allows. Resolved in `valid_destination()` and its
  tests.
- **Bucket 1 — specification updated:** `doc/Specification.md` §5.1.1 and the
  factory-default table now describe the Sheets-only destination and the
  `DEPLOYMENT_ID` placeholder default. Why: the specification is the product
  contract. Not called out in the bucket; recorded here.
- **Bucket 3 — body capture:** The probe captures only
  `len("{\"ok\":true}") + 1` bytes and marks the body ok only for an exact
  match, so a longer or truncated body cannot pass. Why: the receiver contract
  is the exact success JSON, and a fixed small buffer keeps the probe
  allocation-free. Recorded because the bucket only said "read the response
  body".
- **Bucket 3 — status detail:** An API failure keeps the final HTTP status in
  `DestinationTestResult::http_status` and the page appends `(HTTP nnn)` only
  when the status is non-zero; a connectivity failure has no status to show.
  This follows the confirmed "showing the HTTP status as detail when
  available".

## Verification

- Host suites, `format-check`, `clang-tidy`, and the on-target suite
  (`./scripts/dev.py test-esp32 unit-tests/unit-tests-esp32`) pass.
- Manual on-device check against the published Apps Script deployment
  (`@7 - dev.py deploy`) reported success for station, NTP, and destination.

