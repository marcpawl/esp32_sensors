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
| 0 (lowest) | `libutility` | `libutilitytestcases` |
| 1 | `hal_stub`, `hal_hwsim` | `test-hal-stub` |
| 2 | `hwconfig` | |
| 3 | `libespidfcpp` | `libespidfcpptestcases` |
| 4 | `liblogic` | `liblogictestcases` |
| 5 | `libsimulator` | `libsimulatortestcases` |
| 6 | — | `mcgowan`, `donny`, `wifi_hwsim` |
| 7 (highest) | — | `unit-tests-linux`, `unit-tests-esp32` |

`libutility` is header-only. It owns the fixed-capacity containers
(`static_vector`, `static_string`) and depends on no ESP-IDF driver.

`hal_stub` is the pin-free implementation (`linux`) for host tests, the
simulator, and the host-side ESP-IDF fakes. `hal_hwsim` is the opt-in Linux
WiFi backend that replaces only its driver source.

`libespidfcpp` provides C++ wrappers around esp-idf code, to make usage less
error prone.

`liblogic` holds the main application business logic.

`libsimulator` is the host-side simulator component (`linux` only). It is empty
today and must never be required by a chip-target project.

`mcgowan` is the ESP32-S3 firmware.

`donny` is the `linux`-emulated application. `wifi_hwsim` is the opt-in
real-radio integration executable.

The `unit-tests` layer holds only the two consolidated test executables and
their shared ordered runner. It is the highest layer because each driver links
the test-case libraries from every layer below it. The runner executes the
registered cases in platform-layer order.

## Dependency direction

- Layer N may require layers `< N`, never `> N`.
- Never include a higher layer's header, even a header-only one.
- A higher layer may freely use the lower layers: `liblogic` uses the
  and `mcgowan` links `liblogic`, `libespidfcpp`, and
  `libutility`. The firmware links no HAL implementation; `hal_stub` is
  host-only.
- third_part may be used by any layer.

## Platform rules

esp32 targets must not use `hal_stub` or `hal_hwsim`

## Walk order

When creating or moving a component, test project, or application, go from
the lowest layer to the highest.

`LAYER_ORDER` in `scripts/dev.py` carries this sequence; new components or
test projects need an entry there so their place stays pinned.

