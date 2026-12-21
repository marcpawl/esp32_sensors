Goal: `libespidfcpp` contains no Linux-specific OTA code: `ota.cpp` is the
single HTTPS OTA wrapper built for both targets, and `hal_stub` supplies the
host implementation of the ESP-IDF OTA calls it makes.

Core decision: The host OTA behaviour is a scriptable, default-failing model
of the real ESP-IDF C API inside `hal_stub`, covered by `test-hal-stub`,
rather than a `libespidfcpp` linux-only source.

## Buckets

Implementation follows `.opencode/skills/plan_execution/SKILL.md`. Stop for
review after each bucket.

- [x] 1. Model and test the ESP-IDF OTA C API in `hal_stub`
  - Add `components/hal/hal_stub/ota_stub.cpp`, compiling the real
    `esp_https_ota.h` and `esp_ota_ops.h` headers on the host and implementing:
    - `extern "C" esp_err_t esp_https_ota(const esp_https_ota_config_t*)`:
      every call increments the apply counter. A null config, null
      `http_config`, or null/empty `http_config->url` returns
      `ESP_ERR_INVALID_ARG` without changing the recorded URL or scripted
      result. A valid call records the URL and returns the scripted apply
      result, which defaults to `ESP_FAIL`.
    - `extern "C" esp_err_t esp_ota_mark_app_valid_cancel_rollback(void)`:
      increments the mark-valid counter and returns its scripted result,
      which defaults to `ESP_OK`.
  - Add `components/hal/hal_stub/include/hal_stub/ota_stub.hpp` in namespace
    `thermo::ota_stub`, mirroring the `ntp_stub.hpp` style:
    - a `State` struct with `apply_result`, `mark_valid_result`,
      `apply_calls`, `mark_valid_calls`, and `std::string url`;
    - `reset()`, `set_apply_result(esp_err_t)`,
      `set_mark_valid_result(esp_err_t)`, and `state()`; `reset()` restores
      the defaults `ESP_FAIL`, `ESP_OK`, empty URL, and zero counts.
  - Wire `ota_stub.cpp` into `hal_stub/CMakeLists.txt` and its header into the
    target's header sources.
  - The real headers include headers from ESP-IDF components that are empty
    on `linux`, and listing those components in `PRIV_REQUIRES` fails
    configure ("component could not be found"). Keep them out of requirements:
    add the include directories of the missing empty components
    (`esp_https_ota`, `app_update`, `bootloader_support`,
    `esp_bootloader_format`, plus any further missing one the compiler
    reports) via `idf_component_get_property(... COMPONENT_DIR)` and
    `target_include_directories(${COMPONENT_LIB} PUBLIC ...)` so
    `libespidfcpp` inherits them on `linux` through its `hal_stub`
    requirement. Add the headers' non-empty requirements (`esp_http_client`,
    `esp_event`, `esp_partition`, `esp_app_format`, verifying the minimal set)
    as `PRIV_REQUIRES`. Comment why the include directories are added
    manually.
  - Add `components/hal/tests/test-hal-stub/main/test_ota_stub.cpp` and list
    it in that project's `CMakeLists.txt`. Cases:
    - default apply returns `ESP_FAIL`, counts the call, and records the URL;
      default mark-valid increments its counter and returns `ESP_OK`;
    - scripted apply and mark-valid results are returned, and the latest URL
      is recorded across calls;
    - null config, null `http_config`, and null/empty URL return
      `ESP_ERR_INVALID_ARG` without recording a URL or changing the scripted
      result;
    - `reset()` restores every default, including clearing the URL and
      counters.
  - Definition of done:
    `./scripts/dev.py test-linux components/hal/tests/test-hal-stub` passes
    and the cases above cover the stub's success, failure, validation, and
    reset paths.

- [ ] 2. Make `ota.cpp` the only OTA wrapper source
  - Rename `components/espidfcpp/libespidfcpp/src/ota_chip.cpp` to
    `src/ota.cpp` (the target-neutral name matching `ota.hpp`), and delete
    `components/espidfcpp/libespidfcpp/src/ota_linux.cpp`.
  - In `components/espidfcpp/libespidfcpp/CMakeLists.txt`, always compile
    `src/ota.cpp`; remove the linux `ota_linux.cpp` append. Keep
    `OTA_DEPENDENCIES` empty on `linux` and `esp_https_ota app_update` on the
    chip; on `linux` the headers come through `hal_stub`'s public include
    directories. Update the CMake comments to describe the single wrapper and
    the host stub.
  - Update the header comment in
    `components/espidfcpp/libespidfcpp/include/espidfcpp/ota.hpp`: on `linux`
    the host implementation comes from `hal_stub` (same default-failing
    behaviour as before), and logic tests still inject a fake applier. Do not
    change the API.
  - Definition of done:
    `./scripts/dev.py build unit-tests/unit-tests-linux`,
    `./scripts/dev.py test-linux`, and `./scripts/dev.py build mcgowan`
    succeed; no file named `ota_linux.cpp` remains and `ota_chip.cpp` is gone.

- [ ] 3. Update component and layer documentation
  - `components/hal/hal_stub/AGENTS.md`: document the OTA stub model
    (`ota_stub.cpp`/`ota_stub.hpp`), its default-failing/scriptable behaviour,
    and why the real OTA headers plus manually added include directories are
    used instead of mirrored headers.
  - `components/hal/AGENTS.md`: mention the OTA stub case in the
    `test-hal-stub` coverage description.
  - `components/espidfcpp/AGENTS.md`: note that the OTA wrapper is a single
    source built for both targets through the host stub.
  - `.opencode/skills/platform_layers/SKILL.md`: update `libespidfcpp`'s
    dependency-edge description to include the OTA mock supplied by `hal_stub`
    on `linux`.
  - Definition of done: the documentation matches the code, no stale mention
    of `ota_linux.cpp` or `ota_chip.cpp` remains outside
    `doc/plans/archive/`, and `./scripts/dev.py test-linux` still passes.

## Deviations

- Bucket 1: the plan said to locate the empty OTA components' include
  directories with `idf_component_get_property(... COMPONENT_DIR)`. Changed to
  `idf_build_get_property(idf_path IDF_PATH)` and
  `${idf_path}/components/<name>/include` because the narrowed `COMPONENTS`
  lists exclude those components, so they have no component properties to
  query. Resolved: `hal_stub/CMakeLists.txt` adds the explicit IDF paths.
- Bucket 1: the plan said to add the real OTA headers' non-empty requirements
  (`esp_http_client`, `esp_event`, `esp_partition`, `esp_app_format`) as
  `PRIV_REQUIRES`. Changed to `REQUIRES` because `hal_stub` publishes those
  headers' include directories, so consumers such as `test-hal-stub` and
  `libespidfcpp` need the transitive include paths from those headers.
  Resolved: moved them to `REQUIRES` with a comment.
