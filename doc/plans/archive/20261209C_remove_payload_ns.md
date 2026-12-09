# Remove the retired `thermo::logic::payload` namespace

## Goal and core decision

- **Goal:** Remove the retired `thermo::logic::payload` API (its types,
  constants, and `build_batch_json`), its only dead caller in
  `mcgowan/src/run_mode.cpp`, and its tests, while leaving the live
  `thermo::logic::build_json` / `SensorsSample` spreadsheet uploader
  untouched.
- **Core decision:** The §9 batched-upload envelope is retired and must not
  linger as dormant code. Delete it outright rather than keep it compiling,
  because the live RUN path posts `build_json` through
  `Application::post_measurements` and the only caller, `run_mode.cpp`, is
  already compiled out behind `#if 0` in `mcgowan/src/main.cpp`.

## Context (for implementation)

`payload.hpp` currently holds two namespaces:

- `thermo::logic` — **live**. `SensorsSample`, `Payload`, and
  `build_json()` feed `Application` via `MeasurementUploader`. Keep it.
- `thermo::logic::payload` — **retired**. `NamedSample`, `SensorName`,
  `SensorNames`, `DeviceName`, `Payload`, `kMaxSampleJsonBytes`,
  `kMaxHeaderJsonBytes`, `kMaxPayloadSamples`, and `build_batch_json()`.
  Delete it.

Only these callers of the retired namespace exist:

- `mcgowan/src/run_mode.cpp` — `collect_batch()`, `names_for()`,
  `stub_upload()`, and the `logic/payload.hpp` include.
- `components/logic/tests/liblogictestcases/test_payload.cpp` — the whole
  file.
- `components/logic/tests/liblogictestcases/CMakeLists.txt` — the
  `test_payload.cpp` entry in `test_srcs`.
- `scripts/test_dev.py` — a clang-tidy header-filter fixture string that
  names `test_payload.cpp`; it is not a functional dependency but becomes a
  stale path once the file is gone.

`doc/plans/archive/20261209A_post_chip_temp.md` mentions the retired
namespace and the old builder. It is historical record: do not edit it.

The live `build_json()` and its helpers stay in
`components/logic/liblogic/src/payload.cpp`; only the second namespace block
is removed. `test_build_json.cpp` and `test_measurement_uploader.cpp` stay.

## Buckets

### 1. Remove the dead `run_mode.cpp` caller

- [x] **Work:** In `mcgowan/src/run_mode.cpp`:
      - delete the `#include "logic/payload.hpp"` line;
      - delete `collect_batch()` together with the surrounding
        `#pragma GCC diagnostic ignored "-Wanalyzer-use-of-uninitialized-value"`
        push/pop block and the `NOLINT` markers around it (lines 76-102);
      - delete `names_for()` (lines 104-121) and `stub_upload()`
        (lines 123-138);
      - in the `if (batch_ready)` branch, replace the
        `if (stub_upload(cfg, st, readings)) { … } else { … }` block with the
        failure branch only, preceded by a comment and log:
        ```
        // STUB: §3.5 batch upload is not implemented in this legacy path;
        // the live RUN path posts via Application::post_measurements.
        ESP_LOGW(kTag, "STUB: upload not implemented; dropping batch");
        led_task.set_state(logic::LedState::kRun_upload_error);
        if (st.fail_count < 0xFF) {
            st.fail_count++;
        }
        st.last_upload_ok = 0;
        logic::rtc_wifi_cache_clear(st);  // §3.10
        ```
        Keep `cfg`, `st`, and `readings` in use elsewhere; do not delete the
        `logic/temp_format.hpp` include (`kTempNull` is still used by
        `make_record()`).
- [x] **Definition of done:** `./scripts/dev.py build mcgowan` succeeds, and
      `rg "logic::payload|build_batch_json" mcgowan/src` finds nothing.

### 2. Delete the retired-namespace tests

- [x] **Work:** Delete
      `components/logic/tests/liblogictestcases/test_payload.cpp`.
- [x] **Work:** Remove the `"test_payload.cpp"` line from `test_srcs` in
      `components/logic/tests/liblogictestcases/CMakeLists.txt`.
- [x] **Work:** In `scripts/test_dev.py`, in
      `TidyConfigurationTests.test_header_filter_covers_our_sources_and_excludes_vendored_code`,
      change the fixture path ending in `test_payload.cpp` to
      `test_build_json.cpp` in the same directory, so the fixture still names
      a file that exists.
- [x] **Definition of done:** `./scripts/dev.py test-linux
      unit-tests/unit-tests-linux` passes, and
      `rg "test_payload" components scripts` finds nothing outside history.

### 3. Delete the `thermo::logic::payload` code

- [x] **Work:** In `components/logic/liblogic/include/logic/payload.hpp`,
      delete the entire `namespace thermo::logic::payload { … }` block
      (currently lines 56-117, from the opening namespace line through its
      closing comment).
- [x] **Work:** In the same header, update the file header comment: replace
      "Batched-upload payload formatting (§9)." with "Spreadsheet upload body
      formatting (§9).", keeping the `liblogic` rationale and the §9.1/§9.3
      note. Remove the includes that only the deleted block used: `<array>`,
      `<string>`, and `<vector>`. Keep `<chrono>`, `<cstdint>`,
      `logic/limits.hpp`, `utility/static_string.hpp`,
      `utility/static_vector.hpp`, and `utility/temperature.hpp`.
- [x] **Work:** In `components/logic/liblogic/src/payload.cpp`, delete the
      entire second `namespace thermo::logic::payload { … }` block
      (currently lines 142-191). Update the file header comment the same way
      as the header. Keep `<cstddef>`, `<string_view>`,
      `logic/temp_format.hpp`, and `utility/to_string.hpp`; `build_json()` and
      its anonymous-namespace helpers still use them.
- [x] **Definition of done:** `./scripts/dev.py build` and
      `./scripts/dev.py test-linux unit-tests/unit-tests-linux` pass, and
      `rg "payload::(NamedSample|SensorNames|SensorName|DeviceName|Payload)|build_batch_json|kMaxPayloadSamples|kMaxSampleJsonBytes|kMaxHeaderJsonBytes" components mcgowan scripts`
      returns nothing (archived plans excluded).

### 4. Quality gates and sweep

- [x] **Work:** Run, in order: `./scripts/dev.py format`,
      `./scripts/dev.py pycodestyle`,
      `./scripts/dev.py format-check`,
      `./scripts/dev.py build`,
      `./scripts/dev.py build --analyzer`,
      `./scripts/dev.py clang-tidy`, and
      `./scripts/dev.py test-linux`. If a board is attached, also run
      `./scripts/dev.py test-esp32 unit-tests/unit-tests-esp32`.
- [x] **Work:** Confirm the sweep from bucket 3 is still clean and that
      `git status` shows only the files this plan names (plus this plan).
- [x] **Definition of done:** every available gate passes; the only remaining
      mentions of the retired namespace are in
      `doc/plans/archive/20261209A_post_chip_temp.md`.

## Out of scope

- The live `thermo::logic::build_json`, `SensorsSample`, and the
  `MeasurementUploader` retry path.
- Deleting or rewriting the rest of the `#if 0` legacy `run_mode.cpp`; only
  the payload-dependent helpers and call are removed.
- Editing historical plans under `doc/plans/archive/`.
- Renaming `payload.hpp` / `payload.cpp`, even though the file now holds only
  the spreadsheet body builder.

## Deviations

- **Bucket 3:** the original sweep pattern included a bare `DeviceName`, which
  also matched the live `limits::kMaxDeviceNameLength`. The definition of done
  now names the retired symbols with a `payload::` prefix. Resolved by using
  the qualified pattern; the source sweep is clean.
- **Bucket 4:** no board was attached, so the optional
  `test-esp32 unit-tests/unit-tests-esp32` run was skipped.
