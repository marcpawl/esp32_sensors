# Make the HTTP wrapper report responses, not their meaning

## Goal and core decision

- **Goal:** Make `espidfcpp` a pure transport wrapper. `HttpClient::probe()` and
  `post()` return the HTTP status and a bounded response body; the `liblogic`
  layer alone decides that a final 200 with `{"ok":true}` means success, and it
  can still report and log a wrong body or an error page.
- **Core decision:** Both calls return
  `std::expected<HttpResponse, HttpError>`, where `HttpResponse` is
  `{ int http_status; static_string<256> body; bool body_truncated; }`. A
  completed 2xx is the success value. A transport failure or a non-2xx final
  status is `std::unexpected` of
  `std::variant<HttpTransportError, HttpStatusError>`, with each alternative
  carrying the captured `HttpResponse`. A shared `liblogic` helper owns the
  `{"ok":true}` predicate.

## Context (for implementation)

- `components/espidfcpp/libespidfcpp/include/espidfcpp/http_client.hpp` and
  `src/http_client.cpp` currently expose `ProbeBody { not_ok, ok }`,
  `HttpProbeResult { int http_status; ProbeBody body; }`, and
  `probe() -> std::expected<HttpProbeResult, esp_err_t>`. `ProbeBody::ok` is
  set only when the body is exactly `{"ok":true}`, so the wrapper already knows
  the receiver's meaning. `post()` is worse: it returns `bool` and treats the
  same body as success.
- The body capture currently keeps `kSuccessBody.size() + 1` bytes: enough to
  compare the success body, not enough to log an Apps Script HTML fault page.
- `components/logic/liblogic/include/logic/connectivity_test.hpp`
  (`step_destination`) consumes `ProbeBody` and maps `!has_value()` to a
  connectivity failure. The variant must let it separate a transport failure
  from a non-2xx API failure again.
- `components/logic/liblogic/src/application.cpp`
  (`Application::try_post_measurements`) consumes the `bool` from `post()`.
  It must now unwrap the result and apply the shared success predicate.
- `components/logic/tests/liblogictestcases/test_connectivity_test.cpp` has a
  `FakeHttp` returning `HttpProbeResult`; it must return the new result type.
- `components/espidfcpp/tests/libespidfcpptestcases/src/test_http_client.cpp`
  already has a `OneShotServer` that captures the whole request; reuse it.
- `doc/spreadsheet.md` defines the receiver contract: a completed success is
  HTTP 200 whose body is exactly `{"ok":true}`; an error is HTTP 200 with an
  HTML body, or any other completed status. That meaning belongs in `liblogic`.

## Buckets

### 1. Replace the espidfcpp result types and capture

- [x] **Work:** In `http_client.hpp`, remove `ProbeBody` and `HttpProbeResult`
  and add:

      inline constexpr std::size_t kHttpResponseBodyCapacity = 256;

      struct HttpResponse {
          int http_status = 0;
          utility::static_string<kHttpResponseBodyCapacity> body;
          bool body_truncated = false;
      };

      struct HttpTransportError {
          esp_err_t error = ESP_FAIL;
          HttpResponse response;  // status 0; any bytes received so far
      };

      struct HttpStatusError {
          HttpResponse response;  // the non-2xx final response
      };

      using HttpError = std::variant<HttpTransportError, HttpStatusError>;
      using HttpResult = std::expected<HttpResponse, HttpError>;

  Include `<variant>` and `"utility/static_string.hpp"`. Make `probe()` and
  `post()` return `HttpResult` with the same parameters and defaults as now.
- [x] **Work:** In `http_client.cpp`, capture up to
  `kHttpResponseBodyCapacity` bytes in the shared event handler and set
  `body_truncated` when more arrive. Build an `HttpResponse` from the final
  status and the capture. A successful `esp_http_client_perform()` with a 2xx
  status returns the value; a failed perform returns
  `HttpTransportError{err, response}`; any other completed status returns
  `HttpStatusError{response}`. An invalid or empty URL returns
  `HttpTransportError{ESP_ERR_INVALID_ARG, {}}`.
- [x] **Work:** Keep one shared client-configuration/perform path used by both
  methods, including the `application/json` POST header and post field. The
  wrapper logs transport errors only; it must not log or interpret the body or
  call a response a success.
- [x] **Work:** Update `test_http_client.cpp` for the new types and add cases:
  - GET 200 with `{"ok":true}` is a value with status 200, exact body, and no
    truncation;
  - GET 200 with HTML is a value carrying that HTML (the wrapper does not judge
    it);
  - GET 404 and GET 500 are `HttpStatusError` with the status and body;
  - a request that cannot connect and an empty URL are `HttpTransportError`;
  - a body longer than 256 bytes sets `body_truncated` and keeps exactly 256
    bytes;
  - the POST success case still captures a request starting with `POST ` and
    containing the exact body, and a POST 200 with HTML is a value.
- [x] **Definition of done:** `./scripts/dev.py test-linux
      unit-tests/unit-tests-linux` passes with the new cases.

### 2. Add the shared receiver-success helper in `liblogic`

- [x] **Work:** Add `components/logic/liblogic/include/logic/receiver_response.hpp`
  (header-only; list it under `target_sources()` in
  `components/logic/liblogic/CMakeLists.txt`) containing:

      inline constexpr std::string_view kReceiverSuccessBody = R"({"ok":true})";

      [[nodiscard]] constexpr bool is_receiver_success(
          espidfcpp::HttpResponse const& response) noexcept;

  It returns true only when `http_status == 200`, `body_truncated` is false,
  and the complete body equals `kReceiverSuccessBody` exactly.
- [x] **Work:** Add
  `components/logic/tests/liblogictestcases/test_receiver_response.cpp` and
  list it in `test_srcs`.
- [x] **Definition of done:** host cases prove a 200 with the exact body
  succeeds; a 200 with any different body, a truncated success-length prefix,
  a longer body, and a non-200 status fail. `./scripts/dev.py test-linux
  unit-tests/unit-tests-linux` passes.

### 3. Move `ConnectivityTest` to the raw response contract

- [x] **Work:** In `connectivity_test.hpp`, `step_destination` handles the
  `HttpResult`: an `HttpTransportError` is a connectivity failure with status 0;
  an `HttpStatusError` is an API failure with that status; a value uses
  `is_receiver_success()` to choose success or API failure, reporting the
  value's status in both cases. Include `logic/receiver_response.hpp` and
  `<variant>` as needed.
- [x] **Work:** Update `FakeHttp` in `test_connectivity_test.cpp` to return
  `espidfcpp::HttpResult` and let each case script a transport error, a status
  error, or a 2xx body. Keep the existing destination cases and add/adjust one
  that proves a non-2xx status is an API failure with that status, not a
  connectivity failure.
- [x] **Definition of done:** the connectivity cases pass through
      `./scripts/dev.py test-linux unit-tests/unit-tests-linux`, and the
      connectivity page's status for a non-2xx response is preserved.

### 4. Move `Application` to the shared helper

- [x] **Work:** In `application.cpp`, `try_post_measurements` calls
  `http_client_.post(...)` and unwraps the result:
  - a value that passes `is_receiver_success()` returns `SUCCESS`;
  - a value that fails it logs the status and the captured body and returns
    `FAIL`;
  - an `HttpTransportError` logs the transport error and returns `FAIL`;
  - an `HttpStatusError` logs the status (and body) and returns `FAIL`.
  Include `logic/receiver_response.hpp` and `<variant>`.
- [x] **Work:** Do not change `MeasurementUploader`: its `Attempt` remains
  `bool(Payload const&)`, fed by this method.
- [x] **Definition of done:** `./scripts/dev.py build mcgowan` succeeds, and
      the destination passed to `post()` is still
      `configuration_data_.connectivity_.destination`.

### 5. Comments and quality gates

- [x] **Work:** Update the `HttpClient` header comment to describe the raw
  response contract, and remove or rewrite any source comment that still names
  `ProbeBody`, `HttpProbeResult`, or says the wrapper decides success. Do not
  edit archived plans.
- [x] **Work:** Run, in order: `./scripts/dev.py format`,
  `./scripts/dev.py pycodestyle`, `./scripts/dev.py format-check`,
  `./scripts/dev.py build`, `./scripts/dev.py build --analyzer`,
  `./scripts/dev.py clang-tidy`, and `./scripts/dev.py test-linux`. If a
  compilation database is missing, build the named project first. Then, if a
  board is attached, run
  `./scripts/dev.py test-esp32 unit-tests/unit-tests-esp32`.
- [x] **Definition of done:** every available gate passes, and
      `git diff --stat` shows only files this plan names.

## Out of scope

- Changing the retry/backoff policy or the uploader's attempt interface.
- Retaining the whole response body; only the 256-byte window and the
  truncation flag are captured.
- Adding a retry buffer, OTA, or any other change to the partition layout.

## Deviations

- **Buckets 1–4:** the planned `HttpResponse` name collides with the existing
  `espidfcpp::HttpResponse` in `http_server_types.hpp`. The client response is
  named `HttpClientResponse`, the capacity constant
  `kHttpClientResponseBodyCapacity`, and every caller and test uses those
  names. `HttpResult` and the two error structs are unchanged.
- **Bucket 5:** no board was attached, so the optional
  `test-esp32 unit-tests/unit-tests-esp32` run was skipped.
