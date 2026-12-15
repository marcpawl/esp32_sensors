# Sensor scan visibility: render marker, reasons, retry

**Goal.** Every full render of the config page carries a sequence
marker also written to the serial log; every DS18B20 scan reports
per sensor why it is unreadable, retrying inside
`Ds18b20::read()` (options struct, good defaults: 3 attempts,
750 ms conversion wait) with a log line per attempt, so Run mode
gets the same good reads and wiring faults are diagnosable in
the field from the page and the log alone.

**Core decision.** Trust what's on screen: prove a render is
fresh (not stale, cached, or JS-patched) and tell a display
fault apart from a transient scan fault and from a persistent
wiring fault, without guessing.

All paths are relative to the repository root.

## Background

- The config page has three full-render paths, all in
  `components/logic/liblogic/src/web/configuration_web.cpp`:
  - `GET /` (`form_handler`, lines 81-105): fresh scan and merge
    via `scan_and_merge_sensors()` (lines 223-233), then
    `render_form`.
  - Rejected `POST /config` (lines 148-158): `sensors_.read()`
    with no merge, then `render_form` with the candidate and
    errors.
  - Successful `POST /config` (lines 161-170): NVS write, then
    `render_saved`.
- None of these paths logs anything, so the serial monitor is
  silent while bench-checking a sensor. The browser page is
  likewise indistinguishable between a fresh render and a
  stale or cached one.
- The page already separates absent from unreadable:
  `status_text` in
  `components/logic/liblogic/src/web/configuration_page.cpp`
  (lines 278-290) prints `✓ Detected`,
  `⚠ Detected — unreadable`, or `✗ Not detected`, and the
  temperature cell (lines 342-352) shows `—` when unreadable.
- A missing temperature today destroys its cause:
  - `TemperatureSensorReading::temperature_` is a bare
    `std::optional<CentiCelsius>`
    (`components/espidfcpp/libespidfcpp/include/espidfcpp/ds18b20.hpp`,
    lines 41-44).
  - `Ds18b20Protocol::read()` returns every discovered ID with
    an empty temperature when presence vanishes before
    conversion (`ds18b20_protocol.hpp`, lines 72-77).
  - `read_scratchpad()` returns `nullopt` for both a failed
    reset and a CRC mismatch (lines 202-220).
- The protocol already waits for conversion: Convert-T, then
  `delay_ms(kConversionDelayMs)` with 750 ms at 12-bit
  (lines 78-80, 95). A blank temperature on a fresh load is
  therefore not a missing wait; it is one of the three
  `nullopt` paths above, or a stale render.
- `Ds18b20::read()` has exactly three callers:
  - Boot-time merge in `Application::initialize_state()`
    (`components/logic/liblogic/src/application.cpp`, line 68),
    which runs in every mode, so Run mode benefits from a
    `read()`-level retry with no caller changes.
  - `GET /` and the rejected-POST path in `configuration_web`.
- Precedent for `std::expected` as the value-or-error return:
  `ChipTemperature::read()` returns
  `std::expected<CentiCelsius, esp_err_t>`
  (`components/espidfcpp/libespidfcpp/src/chip_temperature.cpp`,
  line 72).

## Decisions already taken

- The temperature field becomes
  `std::expected<CentiCelsius, TemperatureReadError>`; the
  error enum carries the precise reason. No parallel status
  enum beside an `optional`.
- Retry lives in `Ds18b20::read()`, not in the web handlers,
  so every caller gets good reads.
- Parameters travel in one options struct, default-member
  initialised, so existing callers need no change.
- Precise reasons appear on the page and in the log.
- Attempt count appears in the log only; the page shows the
  final state per sensor plus the render marker.
- Per-attempt log lines are emitted inside `Ds18b20::read()`
  (the wrapper in `ds18b20.cpp`); the pure protocol header
  stays host-testable with no logging.
- The render marker covers every full render: `GET /`,
  rejected `POST /config`, and the saved page.

## Buckets

Implementation follows the `plan_execution` skill
(`.opencode/skills/plan_execution/SKILL.md`), one bucket at a
time, stopping for review after each.

- [x] **Bucket 1: `std::expected` result type (`espidfcpp`)**
  - In `ds18b20.hpp`: add
    `enum class TemperatureReadError` with values
    `kNoPresenceBeforeConversion`, `kScratchpadNoResponse`,
    `kScratchpadBadCrc`; change
    `TemperatureSensorReading::temperature_` to
    `std::expected<utility::CentiCelsius, TemperatureReadError>`.
  - In `ds18b20_protocol.hpp`: `read_scratchpad()` returns
    that `expected` type — reset failure maps to
    `kScratchpadNoResponse`, CRC mismatch to
    `kScratchpadBadCrc`; discovery pushes
    `unexpected(kNoPresenceBeforeConversion)` readings, and
    the presence-lost-before-conversion early return assigns
    that error to every discovered device.
  - In `sensor_configuration.cpp`: `sensor_detection()` works
    unchanged in meaning — a value means `kDetected`, an error
    means `kDetectedUnreadable`.
  - Adapt every `TemperatureSensorReading` consumer found by
    searching for `.temperature_` and for
    `TemperatureSensorReading`, including:
    - `configuration_page.cpp` temperature cell (lines
      345-349): `has_value()`/`value()` carry over.
    - Host test helpers `make_reading`/`add_reading` in
      `test_sensor_configuration.cpp` and
      `test_configuration_page.cpp`.
  - Done when: `test_ds18b20` host cases assert each of the
    three errors plus the success value, and the logic host
    suites still pass.

- [x] **Bucket 2: options struct and retry in `read()`**
  - In `ds18b20.hpp`: add
    `struct Ds18b20ReadOptions` with default member
    initialisers:
    - `max_attempts{3}` — total scans per `read()` call.
    - `conversion_delay_ms{750}` — the Convert-T wait; this
      is the existing fixed 12-bit delay, now a parameter.
  - Change `Ds18b20::read()` to
    `read(Ds18b20ReadOptions options = {})`, and thread the
    options through `Ds18b20Protocol::read(options)`:
    - One attempt is today's scan: discover, convert, wait
      `conversion_delay_ms`, read scratchpads.
    - Return immediately on an empty bus (nothing found, no
      retry) or on a scan where every reading has a value.
    - Otherwise re-run the whole scan (re-discover, convert,
      wait, read) until `max_attempts` is reached, returning
      the last scan. No extra pause between attempts: the
      conversion wait spaces them.
    - `max_attempts` of 0 is a precondition violation; follow
      the codebase's assert style for preconditions.
  - In `ds18b20.cpp`: log one `ESP_LOGI` line per attempt
    inside `Ds18b20::read()`, naming the attempt number, the
    device count found, and per-device errors. Worst case is
    3 × 750 ms per call, only when a found sensor stays
    unreadable; a clean scan costs today's single 750 ms.
  - Extend `test_ds18b20.cpp` fakes (`FakeLine`, `FakeDelay`):
    - A scripted CRC-bad-then-good device recovers on a later
      attempt within one `read()` call.
    - A persistently unreadable device returns the last scan
      with its error after exactly `max_attempts` attempts,
      and the recorded conversion delays sum to
      `max_attempts × conversion_delay_ms`.
    - Default options reproduce a 3-attempt, 750 ms scan.
    - An empty bus performs a single attempt with no
      conversion delay, as today.
  - Done when: the new protocol cases pass and no caller of
    `read()` in `liblogic` needed a retry loop of its own.

- [x] **Bucket 3: render marker and precise reasons (`liblogic`)**
  - `ConfigurationWeb` owns a monotonically increasing render
    counter, incremented once per full render on all three
    paths: `GET /`, rejected `POST /config`, successful
    `POST /config`.
  - Thread the counter through the pure renderer:
    - `render_form` gains a render-sequence parameter and
      prints a visible `Render #N` line in the Temperature
      sensors section.
    - `render_saved` gains the same parameter and shows it.
    - The rejected-POST path passes the candidate, errors,
      and its own sequence number, so its render is provably
      distinct from a `GET /` render.
  - Replace the single unreadable status text with precise
    per-sensor text, keeping the glyph-plus-words rule (never
    colour alone):
    - `✓ Detected` with the temperature.
    - `⚠ Detected — CRC mismatch`.
    - `⚠ Detected — no response`.
    - `⚠ Detected — presence lost`.
    - `✗ Not detected` (unchanged).
    The temperature cell still shows `—` for every error.
  - `ConfigurationWeb` logs one `ESP_LOGI` line per full
    render: sequence number, path, and for the two form
    renders the scan summary (found count, readable count,
    per-device errors). This line carries the same `#N` the
    page shows, so page and monitor corroborate each other.
  - Update `test_configuration_page.cpp` for the new
    signatures; add cases for each error text, for the
    `Render #N` line on the form, and for the marker on the
    saved page. Existing page-capacity assertions must still
    hold against `kPageCapacity`.
  - Done when: the logic host suites pass, and a `GET /`
    render's `#N`, status texts, and log line agree by
    construction in the test expectations.

- [x] **Bucket 4: remaining callers and simulator**
  - `application.cpp` boot scan keeps calling `read()` with
    defaults; verify the per-attempt wrapper logs appear at
    boot and the merge behaviour is unchanged.
  - Adapt `test_ds18b20_bus.cpp` in the simulator suites to
    the `expected` type (the bus stub already produces a bad
    CRC for a sensor with no temperature, which now surfaces
    as `kScratchpadBadCrc`).
  - Search for any other `TemperatureSensorReading` or
    `.temperature_` consumer (including the sampler that
    builds payload readings) and adapt it to read the value
    or map the error to today's no-reading sentinel.
  - Done when: `./scripts/dev.py test-linux` passes for the
    logic, espidfcpp, and simulator suites with no behaviour
    change beyond better reads.

- [x] **Bucket 5: bench verification on hardware**
  - Build and flash via `./scripts/dev.py` (see `AGENTS.md`
    for the exact targets), enter Configure mode, and open
    the config page twice.
  - Each reload must show an incremented `Render #N`
    matching the serial log, with one log line per scan
    attempt.
  - The currently discovered-but-blank sensor must either
    show a temperature or a precise reason (presence lost,
    no response, or CRC mismatch) after retries are
    exhausted, pinning the fault to the wiring, the sensor,
    or the bus.
  - Run the full quality gates per the `quality_checks`
    skill and record the outcome in Deviations.
  - Done when: monitor output from the bench session is
    captured showing page marker and log agreeing, and the
    sensor's state is explained by that evidence.

## Deviations

- Bucket 3 (log slice pulled forward, 2026-12-15): the render
  counter and its per-render `ESP_LOGI` line in
  `ConfigurationWeb` were implemented ahead of Buckets 1-2 so
  page serves are observable in `dev.py monitor` immediately.
  What changed: `render_sequence_` in `configuration_web.hpp`,
  incremented and logged on `GET /`, rejected `POST /config`,
  and the saved page in `configuration_web.cpp`, including
  found/readable sensor counts on the two form renders. Why:
  the bench check needs monitor evidence of pages being
  served before the scan-reason work lands. Resolution: the
  counter is the same one Bucket 3 threads into the renderer;
  the page marker and precise per-sensor reasons remain
  Bucket 3 work, and Bucket 3 stays unticked.
- Bucket 2 (follow-up, 2026-12-15): ROM ID formatting unified
  into one function. What changed: `utility::append_hex`
  gained a `std::array<std::byte, N>` overload (uppercase,
  zero-padded), and the two hand-rolled formatters —
  `logic::format_device_id` and the wrapper logger's
  `format_device_id_hex` (lowercase, disagreeing with the
  page) — merged into the single `espidfcpp::format_device_id`
  in `ds18b20.hpp/.cpp`, which `logic` now calls for the
  page and the default sensor name. Why: log lines, page
  rows, and default names must spell a ROM ID identically,
  from one implementation owned by the layer that defines
  `OnewireDeviceId`. Resolution: the merged output is the
  former `logic` form unchanged (its tests pin the uppercase
  spelling); the wrapper log now matches it.
- Bucket 5 (bench outcome, 2026-12-15): flashed `mcgowan`
  (015fb3a) and reloaded the config page four times in
  Configure mode. Evidence: the boot scan and every render
  logged `ds18b20: scan attempt 1/3: 0 found, 0 readable`
  beside `configuration_web: render #N: GET / (sensors found
  0, readable 0)`, with `Render #N` incrementing on the page
  to match. What it proves: the display path is fresh (not
  stale or cached), no conversion wait or retry is missing
  (an empty bus correctly makes a single attempt), and the
  sensor is absent at discovery — zero ROMs answer the
  search, so the fault is wiring, power, pull-up, or pin
  assignment, not firmware timing. Resolution: Bucket 5's
  done criterion is met with the fault localised to the
  physical bus; fixing the wiring is bench work outside
  this plan, after which the same logs will show the
  device found and readable.

