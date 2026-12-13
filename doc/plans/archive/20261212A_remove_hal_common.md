# 20261212A — Remove hal_common and test-hal-common

## Goal

`components/hal/` contains only the Linux-target implementations of ESP-IDF
APIs the distribution does not provide — the deterministic `hal_stub` and the
real-radio `hal_hwsim`, plus the `esp_timer` tests — with `hal_common` and
`test-hal-common` deleted and every live document, build file, tooling check,
and IDE configuration agreeing.

## Core decision

The `hal` group is now purely a host-side ESP-IDF shim layer. The
implementation-free HAL vocabulary no longer exists: sensor capacity lives in
`hwconfig`, and the former DS18B20 vocabulary and `logic/rom_id` were removed
by PR #275.

## Context

- Branch `rm_hal_common` is at merge commit `0766fca` ("Rm ds18b20 types
  (#275)") with a clean working tree.
- `components/hal/hal_common/` holds only `CMakeLists.txt`;
  `components/hal/tests/test-hal-common/` registers no `TEST_CASE` at all.
- `hal_stub` supplies the ESP-IDF APIs that are empty or absent on the `linux`
  target (GPIO, temperature sensor, SNTP, WiFi, deep sleep, `esp_timer`) and
  mirrors the headers those need. `hal_hwsim` is the opt-in real-Linux WiFi
  backend. The chip build links the real ESP-IDF drivers and excludes
  `hal_stub`.
- `doc/plans/archive/` is historical and must not be edited.

## Layer numbering after removal

Renumber contiguously. The numbers live in the `platform_layers` skill,
`LAYER_ORDER` in `scripts/dev.py`, and `unit-tests/ordered_runner.hpp`.

| Layer | Components | Test / application projects |
|---|---|---|
| -1 | — | `unit-tests/esp-idf-stability` |
| 0 | `libutility` | `libutilitytestcases` |
| 1 | `hal_stub`, `hal_hwsim`, `hwconfig` | `test-hal-stub`, `esp_timer` host and board |
| 2 | `libespidfcpp` | `libespidfcpptestcases` |
| 3 | `liblogic` | `liblogictestcases` |
| 4 | `libsimulator` | `libsimulatortestcases` |
| 5 | — | `mcgowan`, `donny`, `wifi_hwsim` |
| 6 | — | `unit-tests-linux`, `unit-tests-esp32` |

Within layer 1 the walk order is `hal_stub`, `hal_hwsim`, `hwconfig`,
`test-hal-stub`, `esp_timer`.

## Buckets

- [x] **Bucket 1 — Rewrite the live prose.**
  - `components/hal/AGENTS.md`: retitle and redefine the group as the Linux
    shims, delete the `hal_common` row, the header-pair contract, the
    strong-type / switch / pole / LED / "WiFi is not a HAL device" vocabulary
    sections, and the `test-hal-common` test instructions; keep the
    mirrored-header contract pointer and the one-implementation rule.
  - `components/logic/AGENTS.md`: remove `hal_common` from the requirements
    and the concept wording; state `liblogic` requires `libespidfcpp`,
    `libutility`, and `sml`, privately `hal_stub` on `linux`.
  - `.opencode/skills/platform_layers/SKILL.md`: remove `hal_common` and
    `test-hal-common` from the layer table, definitions, platform rules, walk
    order, dependency edges, enforcement examples, and the adding/moving-code
    note; renumber every layer per the table above; `components/hal/` holds
    two components and the moved-component example must not name
    `hal_common`.
  - `.opencode/skills/clion/SKILL.md`: drop the `test-hal-common` run-config
    bullet and change the `hal` component build from four test projects to
    three.
  - Done when no live prose names `hal_common` or `test-hal-common` and the
    HAL prose describes only `hal_stub` and `hal_hwsim`.

- [x] **Bucket 2 — Remove the references and delete the projects.**
  - Root `CMakeLists.txt`: remove `test-hal-common` from the layout comment,
    the target-name example, `SUBPROJECTS`, the `STRINGS` property, and
    `KNOWN_SUBPROJECTS`; delete the `if(test-hal-common ...)` block.
  - `mcgowan/CMakeLists.txt`: "three HAL components" becomes two.
  - `components/espidfcpp/libespidfcpp/CMakeLists.txt`: delete the
    "`hal_common` is public..." comment and `hal_common` from `REQUIRES`.
  - `components/logic/liblogic/CMakeLists.txt`: drop `hal_common` from
    `REQUIRES`.
  - `components/simulator/libsimulator/CMakeLists.txt`: drop the
    `hal_common` sentence and `PRIV_REQUIRES` entry.
  - `components/utility/libutility/CMakeLists.txt`: remove the `hal_common`
    clause from the comment.
  - `components/hal/tests/test-hal-stub/CMakeLists.txt`: delete the
    "`hal_stub` pulls in the header-only `hal_common` it implements" clause.
  - `components/logic/liblogic/include/logic/limits.hpp`: make the header
    comment say the sensor count comes from `hwconfig`, drop the `pin_map`
    sentence, and delete the trailing `kRomIdBytes` comment.
  - `scripts/dev.py`: delete the two `LAYER_ORDER` entries and renumber the
    rest; delete the `test-hal-common` lines from the subproject comment and
    the `HAL_COMMON_TEST_DIR` constant; drop `test-hal-common` from
    `ROOT_SUBPROJECTS`; reword the `_layer_order` docstring example.
  - `scripts/test_dev.py`: update the discovery tuple, the
    `_build_directories` expectation, the `PlatformLayerOrderTests`
    inputs/expected order, the host-suite discovery list, and the
    removed-command list; replace
    `test_hal_common_is_ordered_before_the_other_hal_components` with a
    `hal_stub`-before-`hal_hwsim` check; point the tidy-exclude test at a
    surviving header; set `HAL_COMPONENTS = ("hal_stub", "hal_hwsim")`.
  - `unit-tests/ordered_runner.hpp`: delete the `test-hal-common` branch and
    renumber utility `0`, HAL tests `1`, `espidfcpp` `2`, `logic` `3`,
    `simulator` `4`, `kDriverLayer` `6`.
  - `.gitignore`: delete the test-hal-common build and `sdkconfig` lines.
  - `.idea/cmake.xml`: delete the `test-hal-common` profile row and
    `<configuration>`.
  - `.idea/esp32_sensors.iml`: delete the two `test-hal-common`
    `excludeFolder` entries.
  - Delete `.idea/runConfigurations/Linux_ELF__test_hal_common__container.xml`.
  - Delete `components/hal/hal_common/` (only `CMakeLists.txt`) and
    `components/hal/tests/test-hal-common/`.
  - Done when `git grep -n -e hal_common -e test-hal-common -- ':!doc/plans/archive'`
    returns nothing and both directories are gone.

- [x] **Bucket 3 — Verify.**
  - Run `./scripts/dev.py self-check` (the host-side `scripts/test_dev.py`
    suite, including the CLion and layer-order checks). Done when it passes.
  - Run `./scripts/dev.py test-linux` and record the exact result. If the
    container or toolchain blocks it, run the closest build
    (`./scripts/dev.py build components/hal`) and record the result.
  - Confirm the only remaining `hal_common`/`test-hal-common` matches are
    under `doc/plans/archive/`.
  - Done when the checks pass, or a pre-existing failure is recorded under
    `## Deviations`.
  - Results: `self-check: ok (796 tests, 12s)` and
    `test-linux: ok (3 suites, 1:17)`. Both passed.
  - Confirmed: after moving this plan into `doc/plans/archive/`, the only
    remaining matches are under that directory.

## Deviations

- **Bucket 1 — Rewrite the live prose.** The plan's layer table omitted
  `hwconfig`, which sits in layer 1 below `hal_stub` and above
  `libespidfcpp`. Added it to the plan, layer table, walk order, platform
  rules, dependency edges, and enforcement list. Corrected during user review.
- **Bucket 1 — Rewrite the live prose.** The plan restated the
  one-implementation rule and `liblogic`'s layer requirements in the component
  documents. The user asked live docs to refer to
  `.opencode/skills/platform_layers/SKILL.md` instead of duplicating layer
  information, so `components/hal/AGENTS.md` and `components/logic/AGENTS.md`
  now point at that skill and keep only component-local details.

