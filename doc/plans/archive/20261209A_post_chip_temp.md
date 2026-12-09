# Post chip temperature to the spreadsheet

## Goal and core decision

- **Goal:** In RUN mode, upload the chip and DS18B20 temperatures to the
  configured spreadsheet as the new `{"samples":[…]}` body, retrying a failed
  POST five times with a 5/10/20/40 s backoff and dropping the sample once
  those are exhausted, and make the firmware image fit its flash partition
  again.
- **Core decision:** JSON construction and the bounded retry/drop loop live in
  a host-testable `liblogic` uploader, which posts through
  `espidfcpp::HttpClient::post()`. Failed samples are dropped rather than
  buffered for a later boot.

## Context (for implementation)

- `SensorsSample` (`components/logic/liblogic/include/logic/payload.hpp`)
  carries `sample_time_` (currently `std::chrono::utc_clock::time_point`),
  `chip_temperature_`, and `temperature_sensors_`.
- `thermo::logic::build_json(SensorsSample const&)` is a stub in
  `components/logic/liblogic/src/payload.cpp`. The older
  `thermo::logic::payload::build_batch_json` in the same file writes the
  retired envelope and is out of scope.
- `Application::try_post_measurements` and `Application::post_measurements`
  are stubs in `components/logic/liblogic/src/application.cpp`. `run_state()`
  already fills a `SensorsSample` and calls `post_measurements(sample)`.
- `espidfcpp::HttpClient`
  (`components/espidfcpp/libespidfcpp/include/espidfcpp/http_client.hpp`)
  currently exposes only `probe()` (GET). It captures the body and treats an
  exact `{"ok":true}` as success.
- `doc/spreadsheet.md` defines the receiver body, the success body, and the
  one-decimal temperature rule. `logic/temp_format.hpp` implements that rule
  as `format_temp_c_x100`.
- `mcgowan/sdkconfig.defaults` selects `CONFIG_PARTITION_TABLE_SINGLE_APP`
  (1 MB factory partition); the current `mcgowan.bin` is `0x13DE70`
  (1,302,128 bytes). `partitions_singleapp_large.csv` gives a 1500K factory
  partition, and the target flash is 2 MB.

## Buckets

### 1. Fix the app partition size

- [x] **Work:** In `mcgowan/sdkconfig.defaults`, replace
      `CONFIG_PARTITION_TABLE_SINGLE_APP=y` with
      `CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y`, and remove the explicit
      `CONFIG_PARTITION_TABLE_FILENAME="partitions_singleapp.csv"` line so the
      choice selects `partitions_singleapp_large.csv`. Do not edit the
      generated, untracked `mcgowan/sdkconfig`.
- [x] **Definition of done:** `./scripts/dev.py build mcgowan` succeeds and its
      `check_sizes.py` step reports no overflow; the rebuilt image is no larger
      than the 1500K factory partition; `git status` shows no change to
      `mcgowan/sdkconfig`.

### 2. `build_json` emits the receiver body

- [x] **Work:** Change `SensorsSample::sample_time_` to
      `std::chrono::sys_seconds`, and set it in `run_state()` with
      `std::chrono::time_point_cast<std::chrono::seconds>(
      std::chrono::system_clock::now())`. The receiver needs Unix epoch
      seconds, and `system_clock` on the target is set by NTP.
- [x] **Work:** Move `append_json_string` and `append_temp` from the
      `thermo::logic::payload` anonymous namespace up into a
      `thermo::logic` anonymous namespace, so both `build_json` and
      `build_batch_json` share them.
- [x] **Work:** Implement `build_json` to return exactly:

      {"samples":[{"timestamp":<epoch>,"sensors":[
      {"name":"chip","value":<temp>},
      {"name":"<sensor>","value":<temp>},…]}]}

      with no whitespace and no other top-level key.
      - Write the timestamp with `utility::append_uint` from
        `utility/to_string.hpp`, casting the non-negative
        `time_since_epoch()` count to `std::uint32_t`. `Payload` is a
        `static_string`, which satisfies the `CharSink` concept, so the
        number is written straight into the document; do not use
        `std::to_string`, `snprintf`, or a temporary buffer.
      - The chip reading comes first under the name `chip`.
      - Then each `SensorReading` in `temperature_sensors_` order.
      - A reading whose value is `kTempNull` is omitted, not emitted as
        `null`: the receiver rejects non-numeric values and treats a missing
        name as a blank cell.
      - An empty sensor name becomes `sensorN`, where `N` is the reading's
        1-based position in `temperature_sensors_`.
      - Values use `format_temp_c_x100`, which already emits the required
        one decimal place and no quotes, and builds its digits with
        `utility::append_uint`.
- [x] **Work:** Add
      `components/logic/tests/liblogictestcases/test_build_json.cpp`
      and list it in that directory's `CMakeLists.txt` `test_srcs`.
- [x] **Definition of done:** host cases assert the exact body for:
  - a chip plus two named sensors at a known epoch;
  - a chip only, so `"sensors"` holds a single pair;
  - a null chip and a null sensor reading omitted;
  - an empty sensor name rendered as `sensorN`;
  - a sensor name containing `"`, `\`, a newline, and a control byte escaped
    exactly as `build_batch_json` escapes it;
  - a name at the 32-character limit still fitting `kMaxPayloadBytes`.
  `./scripts/dev.py test-linux unit-tests/unit-tests-linux` passes.

### 3. `HttpClient::post` and a task-delay helper

- [x] **Work:** Add to `espidfcpp::HttpClient`:

      [[nodiscard]] bool post(
          char const* url, char const* body, std::size_t body_length,
          std::chrono::milliseconds timeout =
              std::chrono::seconds{10}) noexcept;

      It performs a POST with `Content-Type: application/json`, follows
      redirects as `probe()` does, and returns `true` only when the final
      response is HTTP 200 with the exact body `{"ok":true}`. A transport
      error, a non-200 status, or any other body returns `false`, and the
      wrapper logs the outcome. Reuse the existing body capture and client
      configuration rather than duplicating them.
- [x] **Work:** Add `espidfcpp::TaskDelay` to
      `components/espidfcpp/libespidfcpp/include/espidfcpp/task.hpp`:

      struct TaskDelay {
          void sleep(std::chrono::milliseconds delay) const noexcept;
      };

      Its `sleep` calls `espidfcpp::vTaskDelay(delay)`. It exists so
      `liblogic` can be templated over how it waits and host tests can
      substitute a fake.
- [x] **Work:** Extend `OneShotServer` in the espidfcpp
      `test_http_client.cpp` case file to capture the complete request
      (request line, headers, and body) and expose it. Add cases:
  - a POST whose final response is HTTP 200 with `{"ok":true}` returns
    `true`, and the captured request starts with `POST ` and contains the
    exact body;
  - a POST whose response is HTTP 200 with an HTML body returns `false`;
  - a POST that cannot connect returns `false`.
- [x] **Definition of done:** the new cases and the existing probe cases pass
      through `./scripts/dev.py test-linux unit-tests/unit-tests-linux`.

### 4. `MeasurementUploader` retry loop

- [x] **Work:** Add
      `components/logic/liblogic/include/logic/measurement_uploader.hpp`
      (header-only; list it under `target_sources()` in
      `components/logic/liblogic/CMakeLists.txt`), containing:

      inline constexpr std::size_t kPostAttempts = 5;
      inline constexpr std::chrono::milliseconds kInitialPostBackoff =
          std::chrono::seconds{5};

      template<typename Attempt, typename Sleeper>
      class MeasurementUploader {
        public:
          MeasurementUploader(Attempt attempt, Sleeper& sleeper) noexcept;
          [[nodiscard]] bool post(SensorsSample const& sample) noexcept;
          [[nodiscard]] bool post(Payload const& payload) noexcept;
        private:
          Attempt attempt_;
          Sleeper& sleeper_;
      };

      `Attempt` is a callable `bool(Payload const&) noexcept` that performs one
      POST. `Sleeper` provides a `sleep(std::chrono::milliseconds) noexcept`
      method.
- [x] **Work:** The payload overload runs at most five attempts. It calls
      `attempt_` immediately, and after failures 1 to 4 it sleeps 5 s, 10 s,
      20 s, and 40 s respectively before the next attempt. It returns `true` on
      the first success. After the fifth failure it logs a warning that the
      sample is dropped and returns `false`. The sample overload builds the
      body once with `build_json` and forwards it to the payload overload.
- [x] **Work:** Add
      `components/logic/tests/liblogictestcases/test_measurement_uploader.cpp`
      and list it in `test_srcs`. Use a fake attempt that records each payload
      and returns a scripted sequence, and a fake sleeper that records each
      delay.
- [x] **Definition of done:** host cases prove:
  - success on the first attempt means one call, no sleep, and `true`;
  - success on the third attempt means three calls, delays of 5 s and 10 s,
    and `true`;
  - five failures mean five calls, delays of 5, 10, 20, and 40 s, and `false`;
  - every attempt receives exactly `build_json(sample)`.
  Changing the attempt count or any delay makes a case fail.

### 5. Wire `Application` and update the receiver doc

- [x] **Work:** In `components/logic/liblogic/include/logic/application.hpp`:
  - include `espidfcpp/http_client.hpp`, `espidfcpp/task.hpp`, and
    `logic/measurement_uploader.hpp`;
  - add a private nested adapter whose call operator returns
    `try_post_measurements(payload) == PostMeasurementsResult::SUCCESS`;
  - add members `espidfcpp::HttpClient http_client_`,
    `espidfcpp::TaskDelay task_delay_`, and
    `MeasurementUploader<Adapter, espidfcpp::TaskDelay> uploader_`, in that
    declaration order.
- [x] **Work:** In `components/logic/liblogic/src/application.cpp`:
  - implement `try_post_measurements` as one
    `http_client_.post(configuration_data_.connectivity_.destination.c_str(),
    payload.c_str(), payload.size())` and map `true`/`false` to
    `SUCCESS`/`FAIL`;
  - implement `post_measurements` as `(void)uploader_.post(sample)` and fix
    the `samoples` typo;
  - remove the two `TODO(AI!)` comments.
- [x] **Work:** In `doc/spreadsheet.md`, replace the closing "The device does
      not yet send this payload…" paragraph with a statement that the
      firmware builds this body in `logic::build_json` and posts it in RUN
      mode, retrying briefly and dropping a sample that cannot be delivered.
- [x] **Definition of done:** `./scripts/dev.py build mcgowan` succeeds and no
      `TODO(AI!)` remains at either method. The destination passed to the POST
      is the configured `connectivity_.destination`.

### 6. Quality gates

- [x] **Work:** Run, in order:
      `./scripts/dev.py format`,
      `./scripts/dev.py pycodestyle`,
      `./scripts/dev.py format-check`,
      `./scripts/dev.py build`,
      `./scripts/dev.py build --analyzer`,
      `./scripts/dev.py clang-tidy`, and
      `./scripts/dev.py test-linux`.
      Then, if a board is attached, run
      `./scripts/dev.py test-esp32 unit-tests/unit-tests-esp32`.
- [x] **Work:** Update any comment the new files make stale, especially the
      `payload.hpp` timestamp comment and the `HttpClient` header comment.
- [x] **Definition of done:** every available gate passes, and
      `git diff --stat` shows only the files this plan names.

## Out of scope

- Removing `thermo::logic::payload` and `build_batch_json`; that is a separate
  plan.
- Batching more than one sample per POST, battery voltage, or a retry buffer
  that survives deep sleep. A failed sample is dropped.
- An automated on-target network test against a real deployment; the retry
  and body logic is covered on the host.

## Deviations

- **Bucket 6:** `clang-tidy` needs compilation databases that the default
  `build` does not produce for two projects; `unit-tests/esp-idf-stability`
  and `components/espidfcpp/tests/wifi_ap_death` were built individually
  first. No source change was needed for them.
- **Bucket 6:** the first `test-linux` run after the gates hit two "no HTTP
  response" failures in the existing `test_http_server` cases; a rerun passed
  all suites, so the failure is a pre-existing socket timing flake, not a
  regression from this work.
- **Bucket 6:** no board was attached, so the optional
  `test-esp32 unit-tests/unit-tests-esp32` run was skipped.
