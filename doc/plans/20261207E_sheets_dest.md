# Sheets-only destination and real connectivity test

## Goal and core decision

- **Goal:** Let a user reliably configure the real Google Sheets receiver URL
  so the config test proves RUN can later POST readings to it, and make paste
  mistakes obvious.
- **Core decision:** Destination is Sheets-only (an Apps Script web-app
  `.../exec` URL). On Test or Save, the browser trims everything from `?`
  onward and uses/saves the trimmed value. The destination test passes only
  when `GET` returns the JSON body `{"ok":true}` (per `doc/spreadsheet.md`),
  and the page distinguishes connectivity/transport failure from
  API/response failure. Scope: config destination + test only (RUN upload is
  later).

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
  Success is the body `{"ok":true}`.
- This work is firmware/config UI only; RUN-mode upload is not implemented yet.

## Buckets

- [ ] **1. Sheets-only destination validation**
  - **Work:** Make destination validation Sheets-only. Accept only an Apps
    Script web-app receiver URL (https, `script.google.com` host, path ending
    with `/exec`). Reject:
    - spreadsheet page URLs (`docs.google.com/...`),
    - generic https URLs, and
    - non-`/exec` URLs.
    Update `kDestinationMessage`, the default destination value, and any UI
    copy that implies a generic URL. Update/extend host tests (validation,
    submission, config data defaults, config page rendering as needed).
  - **Definition of done:** `docs.google.com/spreadsheets/...` and
    non-`/exec`/non-script URLs are rejected with the new message; a clean
    `https://script.google.com/macros/s/<id>/exec` URL is accepted; existing
    tests are updated; relevant host suites pass.

- [ ] **2. Browser trims destination on Test and Save**
  - **Work:** In the config-page script (`kScript` in
    `configuration_page.cpp`), trim the destination field value when Test is
    clicked and when Save is submitted. Drop `?` and everything after it
    (removing query and fragment). Replace the field value with the trimmed
    value before building the `/test` request and before collecting changed
    fields for `/config` save. Keep the trim simple (drop from the first `?`
    onward), per the confirmed decision.
  - **Definition of done:** a pasted `.../exec?x=1#gid=0` becomes `.../exec`
    for both Test and Save; the saved/posted value is the trimmed form; page
    script tests/rendered expectations are updated; relevant host suites pass.

- [ ] **3. Destination test verifies `{"ok":true}` and reports connectivity vs
  API failure**
  - **Work:** Make the destination probe confirm the receiver contract from
    `doc/spreadsheet.md`: follow redirects, read the response body, and
    succeed only when the body is the JSON `{"ok":true}`. Distinguish:
    - a connectivity/transport failure (request could not complete / no
      response), from
    - an API/response failure (reachable but wrong status/body / not the
      expected receiver).
    Plumb that distinction through the destination test result
    (`OperationalData` / JSON / connectivity test logic) and render it on the
    config page (for example "connectivity failure" vs "API failure", with
    available detail such as HTTP status). Update the `HttpClient`/probe
    interface as needed and keep it bounded/timeout-limited.
  - **Definition of done:** transport errors surface as a connectivity
    failure; a reachable response that is not `{"ok":true}` (including wrong
    body or a non-success receiver response) surfaces as an API failure; a
    valid redirected `{"ok":true}` response surfaces as success; host tests
    cover connectivity failure, API failure, and success; relevant host suites
    pass.

## Deviations
