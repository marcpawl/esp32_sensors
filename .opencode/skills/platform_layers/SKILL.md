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

The host-side HAL shim layer (layer 1 below) is documented in
`components/hal/AGENTS.md`; this skill owns the rules that connect the layers.

## The layers

| Layer | Components | Test / application projects |
|---|---|---|
| -1 (lowest) | — | `unit-tests/esp-idf-stability` |
| 0 | `libutility` | `libutilitytestcases` |
| 1 | `hal_stub`, `hal_hwsim`, `hwconfig` | `test-hal-stub`, `esp_timer` host and board |
| 2 | `libespidfcpp` | `libespidfcpptestcases` |
| 3 | `liblogic` | `liblogictestcases` |
| 4 | `libsimulator` | `libsimulatortestcases` |
| 5 | — | `mcgowan`, `donny`, `wifi_hwsim`, `donny_hwsim` |
| 6 (highest) | — | `unit-tests-linux`, `unit-tests-esp32` |

`libutility` is header-only. It owns the fixed-capacity containers
(`static_vector`, `static_string`) and depends on no ESP-IDF driver.

`hal_stub` is the pin-free implementation (`linux`) for host tests, the
simulator, and the host-side ESP-IDF fakes. `hal_hwsim` is the opt-in Linux
WiFi backend that replaces only its driver source. They are the only two HAL
components.

`hwconfig` is header-only. It owns the compile-time hardware configuration
(the pin map and sensor capacities) and requires only `hal_stub` on `linux` or
ESP-IDF's `esp_driver_gpio` on the chip.

`libespidfcpp` provides C++ wrappers around esp-idf code, to make usage less
error prone.

`liblogic` holds the main application business logic.

`libsimulator` is the host-side simulator component (`linux` only). It is empty
today and must never be required by a chip-target project.

`mcgowan` is the ESP32-S3 firmware.

`donny` is the `linux`-emulated application. `wifi_hwsim` is the opt-in
real-radio integration executable. `donny_hwsim` is the opt-in HWSIM
variant of `donny`, reusing its `main` sources.

`unit-tests/esp-idf-stability` pins the private `linux` flash-emulation API
that persistent NVS depends on, so it must fail before any other host suite
runs.

The `unit-tests` layer holds only the two consolidated test executables and
their shared ordered runner. It is the highest layer because each driver links
the test-case libraries from every layer below it. The runner executes the
registered cases in platform-layer order.

Within layer 1 the walk order is `hal_stub`, `hal_hwsim`, `hwconfig`,
`test-hal-stub`, `esp_timer`.

## Dependency direction

- Layer N may require layers `< N`, never `> N`.
- Never include a higher layer's header, even a header-only one.
- A higher layer may freely use the lower layers: `liblogic` uses the
  `espidfcpp` wrappers and `hwconfig`, and `mcgowan` links `liblogic`,
  `libespidfcpp`, and `libutility`. The firmware links no HAL implementation;
  `hal_stub` is host-only.
- third_part may be used by any layer.

## Platform rules

| Target | May link | Must not link |
|---|---|---|
| ESP32-S3 (`mcgowan`, `test-esp_timer-board`, `unit-tests-esp32`) | no HAL implementation | `hal_stub`, `hal_hwsim` |
| `linux` (`test-hal-stub`, `donny`, `unit-tests-linux`) | `hal_stub` | `hal_hwsim` |
| `linux` opt-in (`wifi_hwsim`, `donny_hwsim`) | `hal_stub`, `hal_hwsim` | — |
| Platform-neutral components (`libutility`, `hwconfig`, `libespidfcpp`, `liblogic`) | `hal_stub` on `linux` only | `hal_hwsim` |

`libespidfcpp` and `liblogic` build for both the chip and the host. They must
not name a concrete board implementation; they may require `hal_stub` on
`linux` for the mirrored ESP-IDF headers, GPIO mock, and OTA host
implementation, and `libespidfcpp`
may require `hal_hwsim` there in the opt-in radio project.
`liblogic` uses `espidfcpp` wrappers for GPIO-backed devices:
`logic::Board` owns the LEDs, `LedTask` drives that concrete board on both
targets, and the simulator observes the same devices through `SoftLed`.

## Walk order

When creating or moving a component, test project, or application, go from
the lowest layer to the highest.

**Components:**

1. `libutility`
2. `hal_stub`
3. `hal_hwsim`
4. `hwconfig`
5. `libespidfcpp`
6. `liblogic`
7. `libsimulator`

**Test projects:**

1. `unit-tests/esp-idf-stability`
2. `libutilitytestcases`
3. `test-hal-stub`
4. `libespidfcpptestcases`
5. `liblogictestcases`
6. `libsimulatortestcases`
7. `unit-tests-linux`
8. `unit-tests-esp32`

**Applications:**

1. `mcgowan`
2. `donny`
3. `wifi_hwsim`
4. `donny_hwsim`

`scripts/dev.py` orders named paths and discovered targets by these layers,
so sources are compiled, checked, and formatted from lowest to highest. For
`test-linux` that means:

1. `unit-tests/esp-idf-stability`
2. `test-hal-stub`
3. the host `esp_timer` suite
4. `liblogictestcases`
5. `libsimulatortestcases`
6. `unit-tests-linux`

`LAYER_ORDER` in `scripts/dev.py` carries this sequence; new components or
test projects need an entry there so their place stays pinned.

## Current dependency edges

| Component / project | Repository-layer requirements |
|---|---|
| `libutility` | none |
| `hal_stub` | none (ESP-IDF only) |
| `hal_hwsim` | `hal_stub` for the mirrored WiFi headers, `libutility` for fixed strings |
| `hwconfig` | `hal_stub` on `linux`; ESP-IDF `esp_driver_gpio` on chip |
| `libespidfcpp` | `libutility`, `hwconfig`; ESP-IDF `esp_http_server` only; `hal_stub` or `hal_hwsim` on `linux` for the GPIO/TSens/SNTP/WiFi/OTA mocks |
| `liblogic` | `libespidfcpp`, `libutility`, `hwconfig`, `sml`; privately `hal_stub` on `linux` for the GPIO mock |
| `libsimulator` | none yet |
| `mcgowan` | `liblogic`, `libespidfcpp`, `libutility` |
| `donny` | `hal_stub`, `liblogic`, `libespidfcpp`, `libsimulator`, vendored `json` |
| `wifi_hwsim` | `hal_stub`, `hal_hwsim`, `libespidfcpp` |
| `donny_hwsim` | `hal_stub`, `hal_hwsim`, `liblogic`, `libespidfcpp`, `libsimulator`, vendored `json` |
| `libutilitytestcases` | `libutility` |
| `test-hal-stub` | `hal_stub` |
| `libespidfcpptestcases` | `libespidfcpp`, `unity`, `freertos`; `esp_driver_gpio` on chip, `hal_stub` on linux |
| `liblogictestcases` | `unity`, `libespidfcpp`, `liblogic`; privately `hal_stub` on linux only |
| `libsimulatortestcases` | `libsimulator`; privately `libespidfcpp`, `liblogic`, `hal_stub`, `unity` |
| `unit-tests-linux` | every test-case library; privately `hal_stub` |
| `unit-tests-esp32` | chip-safe test-case libraries |

Test projects and case libraries may privately link `hal_stub` even when their
component is platform-neutral: `libespidfcpptestcases` uses the software GPIO
model on the host, `liblogictestcases` instantiates the stub board, and
`libsimulatortestcases` reads the restored levels through the software GPIO
model. This mirrors the components' target-conditional `linux` dependency, not
a precedent for shared logic to name a board implementation.

## Where the rule is enforced

- Each subproject's top-level `CMakeLists.txt` points `EXTRA_COMPONENT_DIRS`
  at one entry per grouping directory:
  - the repo-root `components/` (the `sml` wrapper and `hwconfig`);
  - `components/utility/` (the shared containers);
  - `components/hal/` (the two HAL components);
  - `components/espidfcpp/` (the ESP-IDF wrappers);
  - `components/espidfcpp/tests/` (the test-case library);
  - `components/logic/` (the application logic);
  - `components/simulator/` (the simulator component), where it is linked.

  All entries are needed: ESP-IDF scans a component directory one level deep
  (`__project_component_dir` globs `dir/*` and does not descend), so a grouping
  directory is only found when it is named on its own. Each project also sets
  `EXCLUDE_COMPONENTS` before `project()`: `mcgowan` and
  `unit-tests-esp32` exclude `hal_stub`.
- The projects also narrow `set(COMPONENTS ...)` to `main` plus the components
  they actually need: `hal_stub` on `linux`, `libutilitytestcases` and
  `libespidfcpptestcases` in the consolidated drivers, and the original
  components in their standalone suites. This keeps chip-only ESP-IDF
  components out of the host target and simulator code out of the chip target.
- A component's requirements live in its own `CMakeLists.txt` — under
  `components/hal/<name>/` for the HAL components, under
  `components/espidfcpp/libespidfcpp/` for the ESP-IDF wrappers, under
  `components/logic/liblogic/` for the application logic, under
  `components/simulator/libsimulator/` for the simulator, and under
  `components/<name>/` for the rest. An application's live in
  `<project>/main/CMakeLists.txt` (`donny`'s in
  `components/simulator/exe/donny/main/CMakeLists.txt`). Use `REQUIRES` when the dependency appears
  in public headers, `PRIV_REQUIRES` when only `.cpp` files use it.
- The component *name* is the directory name, not its path:
  `components/hal/hal_stub` is the component `hal_stub`, and
  `components/espidfcpp/tests/libespidfcpptestcases` is the component
  `libespidfcpptestcases`, so every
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
   dependency. A template parameter constrained by the interface the caller
   needs is the usual answer — see `thermo::logic::LedTask<Board>`.
3. Never make `libespidfcpp`, `liblogic`, or `libsimulator` depend on
   `hal_hwsim`, and do not let them name a concrete board implementation:
   `hal_stub` may appear only as the target-conditional `linux` dependency that
   supplies the GPIO and ESP-IDF fakes. `libsimulator` must not be built for
   the chip at all.
4. Before moving an existing class to another component, check what it depends
   on and what depends on it. If a dependency would have to move too, ask the
   user before starting: dependencies may need to move in their own steps
   first.
