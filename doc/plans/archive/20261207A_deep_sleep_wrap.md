# Deep-sleep wrapper (decouple from Board)

## Goal

Decouple deep sleep from `Board` so firmware can enter deep sleep through a
standalone `espidfcpp` function (no `Board` dependency), taking one concrete
step in the stepwise removal of `Board`.

## Core decision

Make `[[noreturn]] void thermo::espidfcpp::deep_sleep(std::chrono::seconds) noexcept`
in `libespidfcpp` the single deep-sleep entry point. The wrapper uses the same
ESP-IDF C API calls and `#include`s on every target (no `#ifdef` in
`espidfcpp`): it validates the duration, converts to microseconds, then calls
`esp_deep_sleep(uint64_t)`. On failure / invalid argument / unexpected return it
aborts. On linux, `hal_stub` provides the minimal `esp_sleep.h` declaration and
a stub `esp_deep_sleep()` implementation that sleeps for at least the requested
duration then `std::exit(0)` to simulate reboot (pausing other FreeRTOS tasks is
nice-to-have, not required). This plan decouples fully: `run_mode` calls the
wrapper directly and `deep_sleep_start` is removed from `Board`/`BoardLike`/the
stub and their tests.

## Context (for the implementer)

- Current board-owned sleep: `thermo::hal::board::Board::deep_sleep_start(std::chrono::seconds)`
  in `components/hal/hal_board/include/hal_board/board.hpp` and
  `components/hal/hal_board/board.cpp` does
  `esp_sleep_enable_timer_wakeup(<us>)` then `esp_deep_sleep_start()` and is
  `[[noreturn]]`. The stub `thermo::hal::stub::BoardStub::deep_sleep_start`
  (`components/hal/hal_stub/include/hal_stub/board_stub.hpp`,
  `components/hal/hal_stub/board_stub.cpp`) records the duration and returns;
  tests assert on `last_deep_sleep()`.
- The board vocabulary/concept is in
  `components/hal/hal_common/include/hal/board_types.hpp` (`BoardLike` requires
  `deep_sleep_start`) and `components/hal/hal_common/include/hal/sleep_types.hpp`.
- Firmware caller: `mcgowan/src/run_mode.cpp` calls
  `board.deep_sleep_start(std::chrono::seconds{sleep_s})`.
- `libespidfcpp` is layer 3 (`components/espidfcpp/libespidfcpp/`). On linux it
  already depends on `hal_stub` (or `hal_hwsim`) for driver substitution (see
  `components/espidfcpp/libespidfcpp/CMakeLists.txt`). `hal_stub`
  (`components/hal/hal_stub/`) mirrors ESP-IDF C headers under `include/` and
  provides stub implementations (see `include/esp_sntp.h` + `ntp_stub.cpp` for
  the pattern).
- Host tests for `libespidfcpp` live in
  `components/espidfcpp/tests/libespidfcpptestcases/` and are wired by
  `components/espidfcpp/tests/libespidfcpptestcases/CMakeLists.txt`.
- Repo conventions apply: C++26, no exceptions/RTTI, no heap, include-block order
  per `cpp-coding-standards`, `[[noreturn]]`/`noexcept` as specified, assert/abort
  on invalid preconditions. A function that asserts/aborts needs the usual
  `*_assert` standalone program and a fork+exec host test (see
  `src/test_wifi_radio_assert.cpp`, `src/test_wifi_radio_assert_host.cpp`,
  `src/wifi_radio_assert_cases.hpp`, and the shared helpers in
  `components/utility/tests/libutilitytestcases/assert_test_support.hpp` /
  `assert_unity_support.hpp`).

## Buckets

- [x] **Bucket 1 — Add `espidfcpp::deep_sleep` wrapper (shared impl) + hal_stub
  linux C API + tests.**
  - Add the linux deep-sleep C API to `hal_stub` (layer 2), mirroring ESP-IDF:
    - Add `components/hal/hal_stub/include/esp_sleep.h` with the minimal
      declarations needed by the wrapper (at least
      `void esp_deep_sleep(uint64_t time_in_us);`), matching ESP-IDF's C API
      shape/name and include guard/style used by other mirrored headers in
      `hal_stub/include/`. Do not add declarations that are not needed.
    - Add `components/hal/hal_stub/deep_sleep_stub.cpp` implementing
      `esp_deep_sleep(uint64_t time_in_us)` for the linux target: sleep for at
      least `time_in_us` microseconds (monotonic, robust to early wake), then
      `std::exit(0)` to simulate reboot. No `#ifdef` needed (this file is only
      built as part of `hal_stub`, which is linux-only).
    - Wire into `components/hal/hal_stub/CMakeLists.txt`: add
      `deep_sleep_stub.cpp` to `SRCS` and `include/esp_sleep.h` to
      `target_sources(${COMPONENT_LIB} PRIVATE ...)`.
  - Add `components/espidfcpp/libespidfcpp/include/espidfcpp/deep_sleep.hpp`
    declaring:
    `[[noreturn]] void deep_sleep(std::chrono::seconds duration) noexcept;`
    in namespace `thermo::espidfcpp`. Document that it sleeps for at least
    `duration` and never returns; on failure/invalid argument it aborts.
  - Add `components/espidfcpp/libespidfcpp/src/deep_sleep.cpp` implementing it
    with **no target `#ifdef` and no difference in API calls / includes between
    targets**:
    - Include the ESP-IDF C header (`"esp_sleep.h"`) inside the standard
      ESP-IDF include wrapper, as other espidfcpp sources do.
    - Validate `duration`: abort (`assert(false && ...)` / `std::abort()`) when
      `duration.count() < 0`. Also abort if converting seconds to microseconds
      would overflow / is not representable as `uint64_t`.
    - Convert to microseconds and call `esp_deep_sleep(static_cast<uint64_t>(...))`.
    - If `esp_deep_sleep` returns, abort (it must never return).
  - Wire the new files into
    `components/espidfcpp/libespidfcpp/CMakeLists.txt`: add `src/deep_sleep.cpp`
    to `ESPIDFCPP_SRCS` and `include/espidfcpp/deep_sleep.hpp` to the
    `target_sources(${COMPONENT_LIB} PRIVATE ...)` header list (keep ordering
    consistent with the file).
  - Add host tests in `components/espidfcpp/tests/libespidfcpptestcases/`:
    - A standalone helper program `src/test_deep_sleep_assert.cpp` (emitted as
      `deep_sleep_assert` executable) that takes a case name argv[1] and runs
      the selected case (exit 0 on missing/unknown case, like the existing
      assert programs). Cases:
        - `sleeps_then_exits` — calls
          `thermo::espidfcpp::deep_sleep(std::chrono::seconds{2})`; the function
          must lead to process exit 0 after sleeping (the linux stub exits 0).
        - `negative_duration_aborts` — calls `deep_sleep(std::chrono::seconds{-1})`
          and must abort.
      (Add a cases header e.g. `src/deep_sleep_assert_cases.hpp` if following
      the wifi pattern, or keep cases in the .cpp — follow the established
      pattern in that test component.)
    - A Unity host test `src/test_deep_sleep.cpp` (linux-only in CMake). It must
      verify:
        - **normal case**: fork+exec the helper with `sleeps_then_exits`, wait
          for it, assert it exited cleanly with status 0 (NOT aborted), and
          assert wall-clock elapsed >= 2 seconds. Do not use
          `assert_program_aborted` for this case (that helper treats non-abort as
          ambiguous with unknown-case); check exit status explicitly.
        - **invalid arg aborts**: fork+exec with `negative_duration_aborts` and
          assert it aborted (use `assert_program_aborted` or equivalent explicit
          check).
  - Wire tests into
    `components/espidfcpp/tests/libespidfcpptestcases/CMakeLists.txt`:
    add `src/test_deep_sleep.cpp` to the linux-only `test_srcs` list; add the
    standalone `deep_sleep_assert` executable in the linux block (same pattern
    as `wifi_radio_assert`: link against `idf::libespidfcpp`, `idf::hal_stub`,
    `idf::libutilitytestcases`; include `src`; set `RUNTIME_OUTPUT_DIRECTORY`
    to `${CMAKE_BINARY_DIR}`; apply `thermo_enable_gcc_analyzer`,
    `thermo_enable_compiler_warnings`, `thermo_enable_ubsan`,
    `thermo_enable_asan`). Add any new header to `target_sources` if needed.
  - **Definition of done:** `./scripts/dev.py test-linux components/espidfcpp/tests`
    (or the full host suite) passes and includes the new deep-sleep cases; the
    real-target code compiles (`./scripts/dev.py build mcgowan` or the esp32
    test/build path that covers libespidfcpp). The normal-case test confirms
    >= 2s sleep then exit 0; the negative-duration case confirms abort. The
    espidfcpp wrapper contains no target-conditional deep-sleep logic.

- [x] **Bucket 2 — Switch `run_mode` to `espidfcpp::deep_sleep`.**
  - In `mcgowan/src/run_mode.cpp`, replace the call
    `board.deep_sleep_start(std::chrono::seconds{sleep_s});` with
    `thermo::espidfcpp::deep_sleep(std::chrono::seconds{sleep_s});` and add the
    needed include (`"espidfcpp/deep_sleep.hpp"`). Keep the existing log line
    and the surrounding backoff/next-sample logic unchanged. Remove the now-unused
    `board.deep_sleep_start` call (the function no longer needs the board for
    sleep).
  - Update any `run_mode` / mcgowan tests that invoke deep sleep through the
    board seam so they compile with the new call path (the `run_mode_cycle`
    template still takes a `BoardLike& board` for other board uses; only the
    sleep call moves). Do not remove `deep_sleep_start` from the board types yet
    (Bucket 3).
  - **Definition of done:** no reference to `board.deep_sleep_start` remains in
    `mcgowan/src/` (or `run_mode` code); `./scripts/dev.py build mcgowan` succeeds
    and the relevant host tests pass.

- [x] **Bucket 3 — Remove `deep_sleep_start` from the Board seam.**
  - Remove `deep_sleep_start` from the `BoardLike` concept in
    `components/hal/hal_common/include/hal/board_types.hpp` (and update the
    concept comment to reflect that deep sleep is no longer a board
    responsibility / is provided by `espidfcpp::deep_sleep`).
  - Remove `deep_sleep_start` from `thermo::hal::board::Board`
    (`components/hal/hal_board/include/hal_board/board.hpp` and
    `components/hal/hal_board/board.cpp`), including the ESP-IDF sleep includes
    that become unused as a result (keep includes that are still needed).
  - Remove `deep_sleep_start`, `last_deep_sleep()`, and the stored
    `last_deep_sleep_` duration from `thermo::hal::stub::BoardStub`
    (`components/hal/hal_stub/include/hal_stub/board_stub.hpp` and
    `components/hal/hal_stub/board_stub.cpp`). Update stub comments that
    reference `deep_sleep_start`.
  - Update tests that reference the removed API:
    - `components/hal/tests/test-hal-common/main/test_hal_board_types.cpp`
      (remove the `deep_sleep_start` method from the concept test dummy, if
      present).
    - `components/hal/tests/test-hal-stub/main/test_hal_board.cpp` (remove/adjust
      cases that call `deep_sleep_start` / `last_deep_sleep`).
    - any other host/on-target tests that call `board.deep_sleep_start()` or
      `last_deep_sleep()` (search for `deep_sleep_start` and `last_deep_sleep`).
  - Do NOT remove the whole Board / BoardLike / stub; only the deep-sleep
    responsibility is removed in this plan.
  - **Definition of done:** `rg -n "deep_sleep_start|last_deep_sleep" components/hal mcgowan/src`
    returns no matches (except maybe historical comments — prefer none); the full
    `./scripts/dev.py test-linux` suite passes; `./scripts/dev.py build mcgowan`
    succeeds.

## Verification notes

- Run quality gates per the `quality_checks` skill before committing each bucket
  (format/check the files you touched; at minimum run the relevant build +
  `test-linux` for the affected suites; run full gates before the final
  bucket/PR as appropriate).
- The linux normal-case test sleeps ~2 real seconds by design (confirmed).

## Deviations

- **Bucket 1 (build wiring):** Added a linux-only
  `target_include_directories(... BEFORE PRIVATE ...)` in
  `components/espidfcpp/libespidfcpp/CMakeLists.txt` so `hal_stub`'s mirrored
  `esp_sleep.h` is found before ESP-IDF's real `esp_sleep.h`. The real header
  exists on the linux target but includes a chip-only `hal/gpio_types.h` that is
  not available there, which broke the build. The espidfcpp source still has no
  target-conditional logic and uses the same `#include`/API call on both
  targets; only the include search order was adjusted.
