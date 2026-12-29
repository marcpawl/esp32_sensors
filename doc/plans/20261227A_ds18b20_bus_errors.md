# DS18B20 bus faults return errors

**Goal.** A faulty 1-Wire bus must never hang the main task or trip the task
watchdog: `Ds18b20::read()` returns a logged bus error through `std::expected`,
Configure mode surfaces it, and Run mode reports it and skips the update
cycle to deep sleep for the polling interval.

**Core decision.** Bus faults are a distinct driver-level error returned
through `std::expected` and logged through the injected logger callback; each
caller decides what to do with the error. Configure mode renders it and Run
mode reports it and sleeps until the next poll.

All paths are relative to the repository root.

## Background

- The hardware has one working DS18B20 (the config page previously showed
  19.1 °C), but the boot log in `/tmp/log.txt` shows `main` stuck in
  `Ds18b20Protocol::discover()` with no `ds18b20 scan attempt` line. The task
  watchdog triggers 5 s later.
- `Ds18b20Protocol::discover()` loops until `last_discrepancy == 0`. On a line
  that reads `0` for both search bits at every bit, every bit looks like a
  branch point and `last_discrepancy` can oscillate forever.
- `GpioLine` currently returns plain `bool`/`void`, so a line stuck low is
  not distinguishable from a short slot or a valid branch.
- `Ds18b20::read()` returns `Ds18b20Readings`; per-device errors already live
  in `TemperatureSensorReading::temperature_` as
  `std::expected<CentiCelsius, TemperatureReadError>`.
- `Application::update_sensor_configuration()` is called during
  `initialize_state()` before `update_mode()`, then merges readings into the
  stored sensor-name mappings.
- `ConfigurationWeb` scans sensors on `GET /` through
  `scan_and_merge_sensors()`, and directly in the rejected `POST /config`
  path. `configuration_page::render_form()` renders the sensor table.
- `run_state()` currently powers off sensors and deep sleeps for
  `configuration_data_.connectivity_.poll_interval_seconds` after a
  successful update cycle.

## Decisions

- Add `Ds18b20Error` to `espidfcpp/ds18b20.hpp` with these variants:
  - `kBusStuckLow` — a released line is still low at the end of a reset or
    bit slot, whether at reset or during search.
  - `kSearchNoResponse` — both search bits read high mid-search after a
    presence was reported.
  - `kSearchDidNotTerminate` — the search exceeded a fixed pass bound.
- `Ds18b20::read()` and `Ds18b20Protocol::read()` return
  `std::expected<Ds18b20Readings, Ds18b20Error>`.
- Per-device errors stay in `TemperatureSensorReading::temperature_`; only
  bus/search-level faults use `Ds18b20Error`.
- An empty bus (reset reports no presence during discovery) remains a
  successful read with zero readings.
- Bus faults are retried up to `Ds18b20ReadOptions::max_attempts`. The
  injected logger is called for each failed attempt, and the delay
  abstraction yields one tick between failed attempts so `IDLE0` can run.
- The injected logger callback receives the attempt's `std::expected`
  result, so error logging is testable without capturing `ESP_LOG` output.
- `EspAttemptLogger` logs failed attempts at error level with the error
  text; successful attempts keep the existing scan and per-device logs.
- Configure mode keeps booting with existing mappings unchanged when the boot
  scan fails; the page surfaces the error on each render.
- Run mode logs the scan error and skips NTP, POST, and OTA for that cycle,
  then powers off sensors and deep sleeps for the polling interval.
- The firmware still marks a booted image valid before taking the Run-mode
  error sleep; a sensor fault is a hardware error, not a firmware crash.

## Buckets

Implementation follows `.opencode/skills/plan_execution/SKILL.md`. Stop for
review after each bucket.

- [x] 1. Return and test bus errors from the DS18B20 driver
  - In `components/espidfcpp/libespidfcpp/include/espidfcpp/ds18b20.hpp`:
    - Add `enum class Ds18b20Error : std::uint8_t` with
      `kBusStuckLow`, `kSearchNoResponse`, and `kSearchDidNotTerminate`.
    - Add a constexpr `to_string(Ds18b20Error)` returning a short
      human-readable description for logs and the page.
    - Add `using Ds18b20ReadResult = std::expected<Ds18b20Readings,
      Ds18b20Error>;`.
    - Change `Ds18b20::read()` to return `Ds18b20ReadResult`.
    - Update the header comments for the new error contract.
  - In
    `components/espidfcpp/libespidfcpp/include/espidfcpp/detail/ds18b20_protocol.hpp`:
    - Change the `LineLike` concept to require:
      - `reset() noexcept -> std::expected<bool, Ds18b20Error>`
      - `write_bit(bool) noexcept -> std::expected<void, Ds18b20Error>`
      - `read_bit() noexcept -> std::expected<bool, Ds18b20Error>`
    - Add `{ delay.yield() } noexcept -> std::same_as<void>` to `DelayLike`.
    - Change `AttemptLoggerLike` to take
      `Ds18b20ReadResult const&` instead of `Ds18b20Readings const&`.
    - Change `read()` to return `Ds18b20ReadResult`; on an error attempt,
      log it through the injected logger, call `delay_.yield()` if another
      attempt remains, and return the last error when attempts are exhausted.
    - Propagate line errors from reset, write, and read operations through
      `discover()`, `scan_once()`, and `read_scratchpad()`.
    - Treat a discovery reset with value `false` as an empty bus (success
      with no readings). Treat a conversion or scratchpad reset with value
      `false` as today's per-device presence errors.
    - Return `kSearchNoResponse` when a search reads both bits high mid-pass
      after presence was reported.
    - Bound search passes with a named constant (for example
      `kMaxSearchPasses = 64`) and return `kSearchDidNotTerminate` when the
      bound is reached.
  - In `components/espidfcpp/libespidfcpp/src/ds18b20.cpp`:
    - Change `GpioLine::reset()`, `write_bit()`, and `read_bit()` to the
      `std::expected` signatures above.
    - After each slot's final release delay, check the line is high; if it
      is still low return `std::unexpected(Ds18b20Error::kBusStuckLow)`.
    - Add `FreeRtosDelay::yield()` using `vTaskDelay(1)` so the current task
      blocks for a tick and `IDLE0` can run.
    - Update `EspAttemptLogger` to receive `Ds18b20ReadResult const&`: log
      `ESP_LOGE(kTag, "scan attempt %u/%u failed: %s", ...)` on error, and
      keep the existing logs for successful attempts.
  - Update all callers in this bucket just enough to compile with the new
    result type; `Application::update_sensor_configuration()` logs and leaves
    mappings unchanged on error, and `ConfigurationWeb` logs and renders an
    empty scan on error. The full caller behaviour lands in buckets 2 and 3.
  - Update `components/espidfcpp/tests/libespidfcpptestcases/src/test_ds18b20.cpp`:
    - Make `FakeLine` return `std::expected` and add fault injection for
      reset-end stuck low, mid-search stuck low, search no-response, and
      non-terminating `0/0` search bits without a line error.
    - Make `FakeDelay` record yields.
    - Make `RecordingLogger` record expected results and errors.
    - Add cases for each error condition; assert the result error, the
      logger callback saw the error, and the yield count equals failed
      attempts minus one. Also cover transient bus fault recovery and
      exhausted retries.
    - Keep all existing healthy, empty-bus, multi-device, retry, and
      decoding cases passing.
  - Update `components/simulator/tests/libsimulatortestcases/test_ds18b20_bus.cpp`
    to unwrap the `std::expected` result for the healthy stub cases.
  - Definition of done: `./scripts/dev.py test-linux
    unit-tests/unit-tests-linux` and `./scripts/dev.py build mcgowan` pass,
    and every `Ds18b20Error` condition is asserted through the injected
    logger callback.

- [x] 2. Make Run mode report sensor errors and skip to deep sleep
  - In `components/logic/liblogic/include/logic/application.hpp` and
    `components/logic/liblogic/src/application.cpp`:
    - Make `update_sensor_configuration()` return
      `std::expected<void, espidfcpp::Ds18b20Error>`, leaving mappings and
      NVS untouched on error.
    - Have `initialize_state()` keep running through mode selection and LED
      state, and return the sensor scan result to `application_main()`.
    - In `application_main()`, after `mark_running_image_valid()`, if the
      mode is Run and the sensor scan failed: log the error at error level
      with `to_string()`, power off sensors, and deep sleep for the
      configured polling interval.
    - Extract the power-off plus `espidfcpp::deep_sleep(...)` pair into one
      helper and use it from both the Run-mode error path and the normal end
      of `run_state()`.
    - Configure mode ignores the boot scan result for control flow; its page
      will surface errors on render.
  - Definition of done: `./scripts/dev.py build mcgowan` and
    `./scripts/dev.py test-linux unit-tests/unit-tests-linux` pass; code
    inspection shows Run-mode sensor error cannot reach `run_state()` and
    deep sleeps for the configured poll interval.

- [x] 3. Surface sensor bus errors on the configuration page
  - In
    `components/logic/liblogic/include/logic/web/configuration_web.hpp` and
    `components/logic/liblogic/src/web/configuration_web.cpp`:
    - Change `scan_and_merge_sensors()` to return
      `std::expected<espidfcpp::Ds18b20Readings,
      espidfcpp::Ds18b20Error>` and log the error at error level.
    - In `form_handler()` (`GET /`), handle the expected result: on error
      render the form with empty readings and the error, and do not merge or
      persist mappings.
    - In `submit_handler()`'s rejected-`POST /config` re-render path, handle
      the sensor read expected result the same way, preserving the rejected
      candidate and field errors.
  - In `components/logic/liblogic/include/logic/web/configuration_page.hpp`
    and `components/logic/liblogic/src/web/configuration_page.cpp`:
    - Add `std::optional<espidfcpp::Ds18b20Error> sensor_error =
      std::nullopt` to `render_form()`.
    - When `sensor_error` is set, render an error alert in the Temperature
      sensors section containing human-readable text from
      `espidfcpp::to_string(*sensor_error)`; known mappings still render in
      the table as not detected with `—` temperatures.
  - Add cases in
    `components/logic/tests/liblogictestcases/test/web/test_configuration_page.cpp`
    that render each `Ds18b20Error` variant and assert the alert text and
    error description appear in the page; existing render tests continue to
    pass with the default parameter.
  - Definition of done: `./scripts/dev.py test-linux
    unit-tests/unit-tests-linux` and `./scripts/dev.py build mcgowan` pass;
    page tests cover every `Ds18b20Error` variant.

- [x] 4. Quality gates and hardware verification
  - Run `./scripts/dev.py test-linux` and `./scripts/dev.py build mcgowan`.
  - Run the quality checks required before committing (`./scripts/dev.py qc`
    or the individual gates after the changes) and fix any findings.
  - Build, flash, and monitor `mcgowan` on the board with the working sensor:
    verify boot completes without a task-watchdog warning and the sensor is
    read normally. If a stuck-low fault can be induced safely, verify the
    error log appears and the device does not hang; restore the healthy
    wiring afterward.
  - Definition of done: host tests and build pass, quality gates pass, and
    the flashed board boots and reads the healthy sensor without the task
    watchdog.

## Deviations
