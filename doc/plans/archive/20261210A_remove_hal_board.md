# Remove the `hal_board` component

## Goal

Remove the now-dead `hal_board` component and every live reference to it, so
the repository no longer advertises or builds an unused board implementation.

## Core decision

Keep the stub-side board layer (`BoardPins`, `BoardLike`, `BoardStub`,
`sleep_types`) and its tests exactly as they are; only the hardware
`hal_board` component and the things that point at it are removed.

## Context

- `hal_board` provides only `Board` (`init_all()` plus wake-cause reporting)
  and `InterruptHandle`.
- Nothing outside the component includes it. The firmware's board is
  `logic::Board`; the interrupt owner is `espidfcpp::InterruptHandle`.
- After the 1-Wire bus moved to `libespidfcpp`, the component owns no device.
- `hal_stub` stays. It provides the host ESP-IDF fakes and `BoardStub`, and
  `BoardStub`'s tests stay.
- Archived plans under `doc/plans/archive/` are history and are not edited.

## Buckets

Commit each bucket, and the pause for review.
Prior to git ship, move this plan to archive and commit.

### 1. Disconnect the builds

- [x] Delete `components/hal/hal_board/`.
- [x] Remove `hal_board` from `REQUIRES` in
      `mcgowan/main/CMakeLists.txt`.
- [x] Delete each `set(EXCLUDE_COMPONENTS hal_board)` and its explanatory
      comment from:
  - `components/hal/tests/test-hal-stub/CMakeLists.txt`
  - `components/hal/tests/esp_timer/stub/CMakeLists.txt`
  - `components/simulator/exe/donny/CMakeLists.txt`
  - `components/simulator/exe/wifi_hwsim/CMakeLists.txt`
  - `unit-tests/unit-tests-linux/CMakeLists.txt`
- [x] Keep `set(EXCLUDE_COMPONENTS hal_stub)` in `mcgowan/CMakeLists.txt`:
      the firmware links no HAL implementation, and the stub's C fakes must
      not join the chip build. Reword the comment above it so it no longer
      says `hal_board` is the reason.
- [x] Reword the remaining comments that describe the deleted pair:
  - the `ESP32-S3 firmware (hal_board)` line in the root `CMakeLists.txt`
  - the "exactly one of `hal_board` and `hal_stub`" header in
    `components/hal/hal_stub/CMakeLists.txt`
  - the "Only the `hal_board` / `hal_stub` pair is exclusive" line in
    `components/hal/hal_common/CMakeLists.txt`

**Done when:** `./scripts/dev.py build` succeeds, every host project
configures, and `rg 'EXCLUDE_COMPONENTS hal_board'` returns nothing.

### 2. Update the tooling

- [x] In `scripts/dev.py`:
  - remove `("components/hal/hal_board", (2, 0))` from `LAYER_ORDER`
  - reword the layout comment that says the firmware links `hal_board`
  - reword the compilation-database comment that names the
    `hal_board`/`hal_stub` split
- [x] In `scripts/test_dev.py`:
  - rewrite the HAL layer-ordering test, which reads
    `components/hal/hal_board/board.cpp`; use a path that still exists
    (for example `components/hal/hal_stub/board_stub.cpp`) and keep the
    ordering intent
  - remove `"hal_board"` from `HAL_COMPONENTS`

**Done when:** `./scripts/dev.py self-check` passes.

### 3. Update live prose and source comments

- [x] `components/hal/AGENTS.md`: remove the `hal_board` row, the
      "exactly one implementation" paragraph, and every claim that a
      hardware counterpart exists. Keep `BoardStub`, `BoardLike`, and
      `sleep_types` documented.
- [x] `.opencode/skills/platform_layers/SKILL.md`: update the layer table,
      project/implementation table, dependency table, walk order, and prose.
- [x] `.opencode/skills/clion/SKILL.md`: replace the `hal_board` example of
      an Xtensa-only component with one that still exists.
- [x] `.opencode/skills/markdown/SKILL.md`: the `mcgowan/` example says it
      links `hal_board`.
- [x] `.opencode/skills/cpp-coding-standards/SKILL.md`: replace the
      `hal_board/switch.hpp` include example with a live header.
- [x] `components/simulator/AGENTS.md`: reword "`hal_board` cannot link on
      `linux`".
- [x] `components/logic/AGENTS.md` and
      `components/logic/liblogic/CMakeLists.txt`: reword comments that use
      `hal_board` as the forbidden dependency.
- [x] Source comments in `hal_common` (`board_types.hpp`, `sleep_types.hpp`,
      `gpio.hpp`) and `hal_stub` (`board_stub.hpp`, `include/hal/gpio.hpp`,
      `CMakeLists.txt`) must describe `BoardStub` as the remaining board
      implementation, not as a mirror of `hal_board`.
- [x] Test comments and tags:
  - `tests/test-hal-stub/main/test_board_stub.cpp`
  - `tests/test-hal-common/main/test_board_types.cpp`
  - `tests/test-hal-common/main/test_hal_gpio.cpp`

  Rename the `[hal_board]` and `[hal_board_types]` tags to `[board_stub]`
  and `[board_types]` so no stale component name survives.
- [x] Do not edit `doc/plans/archive/`.

**Done when:** `rg -n 'hal_board' --glob '!doc/plans/**'` returns nothing.

### 4. Verify

- [x] Run `./scripts/dev.py self-check`.
- [x] Run `./scripts/dev.py qc` (format, build, host tests, spreadsheet
      tests, clang-tidy) and fix anything it reports.
- [x] Run the grep from bucket 3 one last time.

**Done when:** `self-check` and `qc` pass, the grep is clean, and
`git status` holds only intended changes.

## Deviations

- Renamed `tests/test-hal-stub/main/test_hal_board.cpp` to
  `test_board_stub.cpp` and `tests/test-hal-common/main/test_hal_board_types.cpp`
  to `test_board_types.cpp` (with their `CMakeLists.txt` entries and
  cross-references) so the done-when grep is clean; the plan's tag rename alone
  would have left the component name in the file names.
- Removed the remaining live `hal_board` references the plan did not list but
  the done-when grep covers: `BACKLOG.md`, `.idea/cmake.xml`,
  `components/logic/tests/liblogictestcases/test_led_runner.cpp`, and the
  `sleep_types.hpp` / `board_types.hpp` comments that still named the deleted
  component.
- Renamed the `TEST_CASE` descriptions from "hal board" to "board stub" /
  "board types" so the stale name does not survive in test output either.

