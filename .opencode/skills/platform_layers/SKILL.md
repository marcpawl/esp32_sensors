---
name: platform_layers
description: The repository's platform layers and their dependency rules. Use
  when adding, moving, or reviewing a component or test project, when choosing
  which HAL implementation or ESP-IDF dependency to link, or when listing
  components and tests.
---

# Platform layers

The code is organized in layers. A layer may use the layers below it; a lower
layer must never use a higher one. The rule applies to both CMake requirements
(`REQUIRES` / `PRIV_REQUIRES`) and `#include`s — a header-only dependency is
still a dependency.

The hardware-abstraction layer (layers 1 and 2 below) is documented in
`components/hal/AGENTS.md`; this skill owns the rules that connect the layers.

## The layers

| Layer | Components | Test / application projects |
|---|---|---|
| 0 (lowest) | `libutility` | `test-utility` |
| 1 | `hal_common` | `test-hal-common` |
| 2 | `hal_board`, `hal_stub` | `test-hal-stub` |
| 3 | `libespidfcpp` | `test-espidf-cpp-linux`, `test-espidf-cpp-esp32` |
| 4 | `liblogic` | `test-logic` |
| 5 | `libsimulator` | `test-simulator` |
| 6 | — | `mcgowan`, `donny` |
| 7 (highest) | — | `unit-tests-linux`, `unit-tests-esp32` |

`libutility` is header-only. It owns the fixed-capacity containers
(`static_vector`, `static_string`) and depends on no ESP-IDF driver.

`hal_common` is header-only.

`hal_board` is the GPIO-backed implementation (ESP32-S3);

`hal_stub` is the pin-free implementation (`linux`).

`libespidfcpp` provides C++ wrappers around esp-idf code, to make usage less
error prone.

`liblogic` holds the main application business logic.

`libsimulator` is the host-side simulator component (`linux` only). It is empty
today and must never be required by a chip-target project.

`mcgowan` is the ESP32-S3 firmware.

`donny` is the `linux`-emulated application.

The `unit-tests` layer holds only the two consolidated test executables and
their shared ordered runner. It is the highest layer because each driver links
the test-case libraries from every layer below it. The runner executes the
registered cases in platform-layer order.

## Dependency direction

- Layer N may require layers `< N`, never `> N`.
- Never include a higher layer's header, even a header-only one.
- A higher layer may freely use the lower layers: `liblogic` uses the
  `hal_common` vocabulary, and `mcgowan` links `hal_board` and `liblogic`.
- third_part may be used by any layer.

## Platform rules

| Target | May link | Must not link |
|---|---|---|
| ESP32-S3 (`mcgowan`, `test-espidf-cpp-esp32`, `test-esp_timer-board`, `unit-tests-esp32`) | `hal_board` | `hal_stub` |
| `linux` (`test-utility`, `test-hal-common`, `test-hal-stub`, `test-logic`, `test-espidf-cpp-linux`, `test-simulator`, `donny`, `unit-tests-linux`) | `hal_stub` | `hal_board` |
| Platform-neutral components (`libutility`, `hal_common`, `libespidfcpp`, `liblogic`) | neither | both |

`libespidfcpp` and `liblogic` build for both the chip and the host, so they
must not name either HAL implementation. They use the `hal_common` vocabulary
instead and stay implementation-agnostic with templates and concepts: for
example `logic/led_task.hpp` is templated on `hal::BoardLike`, and `mcgowan`
supplies `hal::board::Board` while the host tests supply `hal::stub::BoardStub`.

`hal_common` is shared by everything and is never excluded.

## Walk order

When creating or moving a component, test project, or application, go from
the lowest layer to the highest.

**Components:**

1. `libutility`
2. `hal_common`
3. `hal_board`
4. `hal_stub`
5. `libespidfcpp`
6. `liblogic`
7. `libsimulator`

**Test projects:**

1. `test-utility`
2. `test-hal-common`
3. `test-hal-stub`
4. `test-espidf-cpp-linux`
5. `test-espidf-cpp-esp32`
6. `test-logic`
7. `test-simulator`
8. `unit-tests-linux`
9. `unit-tests-esp32`

**Applications:**

1. `mcgowan`
2. `donny`

`scripts/dev.py` orders named paths and discovered targets by these layers,
so sources are compiled, checked, and formatted from lowest to highest. For
`test-linux` that means:

1. `test-utility`
2. `test-hal-common`
3. `test-hal-stub`
4. the host `esp_timer` suite
5. `test-espidf-cpp-linux`
6. `test-logic`
7. `test-simulator`
8. `unit-tests-linux`

`LAYER_ORDER` in `scripts/dev.py` carries this sequence; new components or
test projects need an entry there so their place stays pinned.

## Current dependency edges

| Component / project | Repository-layer requirements |
|---|---|
| `libutility` | none |
| `hal_common` | `libutility`; ESP-IDF `esp_common` only |
| `hal_board` | `hal_common` |
| `hal_stub` | `hal_common` |
| `libespidfcpp` | `libutility`; ESP-IDF `esp_http_server` only |
| `liblogic` | `libespidfcpp`, `libutility`, `hal_common`, `sml` |
| `libsimulator` | none yet |
| `mcgowan` | `hal_board`, `liblogic`, `libespidfcpp`, `libutility` |
| `donny` | `hal_stub`, `liblogic`, `libespidfcpp`, `libsimulator`, vendored `json` |
| `test-utility` | `libutility` |
| `test-hal-common` | `hal_common`; privately `hal_stub` |
| `test-hal-stub` | `hal_stub` |
| `test-espidf-cpp-lib` (component `test-espidf-cpp-lib`) | `libespidfcpp`, `unity`, `freertos`; `esp_driver_gpio` on chip, `hal_stub` on linux |
| `test-espidf-cpp-linux` | `test-espidf-cpp-lib`; privately `libespidfcpp`, `hal_stub` |
| `test-espidf-cpp-esp32` | `test-espidf-cpp-lib`, `unity`, `esp_driver_gpio`, `freertos` |
| `test-logic` | `liblogic`; privately `libespidfcpp`, `hal_stub` |
| `test-simulator` | `libsimulator`; privately `unity` |
| `unit-tests-linux` | every test-case library; privately `hal_stub` |
| `unit-tests-esp32` | chip-safe test-case libraries |

Test projects may privately link `hal_stub` even when their component is
platform-neutral: `test-hal-common` needs the concrete device types because the
`hal_common` concepts name them, and `test-espidf-cpp-linux` keeps the requirement
for parity and future HAL-facing tests. This is a test-project allowance, not a
precedent for a component — `libespidfcpp` and `liblogic` themselves must
never require either implementation.

## Where the rule is enforced

- Each subproject's top-level `CMakeLists.txt` points `EXTRA_COMPONENT_DIRS`
  at one entry per grouping directory:
  - the repo-root `components/` (the `sml` wrapper);
  - `components/utility/` (the shared containers);
  - `components/hal/` (the three HAL components);
  - `components/espidfcpp/` (the ESP-IDF wrappers);
  - `components/espidfcpp/tests/` (the shared test component);
  - `components/logic/` (the application logic);
  - `components/simulator/` (the simulator component), where it is linked.

  All entries are needed: ESP-IDF scans a component directory one level deep
  (`__project_component_dir` globs `dir/*` and does not descend), so a grouping
  directory is only found when it is named on its own. Each project also sets
  `EXCLUDE_COMPONENTS` before `project()`: `mcgowan` excludes `hal_stub`; every
  `linux` project excludes `hal_board`. `hal_common` is never excluded.
- The `linux` projects also narrow `set(COMPONENTS ...)` to `main` plus
  `hal_stub` (and `liblogic` in `test-logic`, so the component is built now
  that it has `.cpp` files; `libsimulator` in `test-simulator` and `donny`), so
  the host target does not try to build chip-only ESP-IDF components.
- A component's requirements live in its own `CMakeLists.txt` — under
  `components/hal/<name>/` for the HAL components, under
  `components/espidfcpp/libespidfcpp/` for the ESP-IDF wrappers, under
  `components/logic/liblogic/` for the application logic, under
  `components/simulator/libsimulator/` for the simulator, and under
  `components/<name>/` for the rest. An application's live in
  `<project>/main/CMakeLists.txt` (`donny`'s in
  `components/simulator/exe/donny/main/CMakeLists.txt`). Use `REQUIRES` when the dependency appears
  in public headers, `PRIV_REQUIRES` when only `.cpp` files use it.
- The component *name* is normally the directory name, not its path (the shared test component is the deliberate exception: directory
  `test-espidf-cpp-lib`, component `test-espidf-cpp-lib` via `NAME`):
  `components/hal/hal_common` is the component `hal_common`, so every
  `REQUIRES`, `PRIV_REQUIRES`, `EXCLUDE_COMPONENTS` and `set(COMPONENTS ...)`
  names the component and needs no change when a component moves.
- `scripts/dev.py` must keep `components` in `ROOTS`: it is the pathspec
  clang-format walks and the source of the clang-tidy header filter, so a
  component left out of it is silently unformatted and unanalyzed.
  `HalComponentCoverageTests` in `scripts/test_dev.py` pins that.

## Adding or moving code

1. Place the new code in a layer first, then declare only downward
   requirements.
2. If it needs something from a higher layer, move the code up or invert the
   dependency. A template parameter constrained by a `hal_common` concept is
   the usual answer — see `thermo::logic::LedTask<Board>`.
3. Never make `libespidfcpp`, `liblogic`, or `libsimulator` depend on
   `hal_board` or `hal_stub`; that breaks one of the two builds. `libsimulator`
   must not be built for the chip at all.
4. Before moving an existing class to another component, check what it depends
   on and what depends on it. If a dependency would have to move too, ask the
   user before starting: dependencies may need to move in their own steps
   first.
