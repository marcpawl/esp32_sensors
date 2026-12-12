# The HAL shims

`components/hal/` holds the host-side Linux implementations of the ESP-IDF
APIs the distribution does not provide. Root guidance is in `../AGENTS.md`;
layering rules are in the `platform_layers` skill. `hal_stub/AGENTS.md` covers
the mirrored ESP-IDF headers.

## Components

| Component | Kind | Linked by | Provides |
|---|---|---|---|
| `hal_stub` | `.cpp` | host tests, simulator | pin-free software stubs |
| `hal_hwsim` | `.cpp` | opt-in `wifi_hwsim` | real Linux WiFi backend |

The HAL is a host-side ESP-IDF shim layer; the concrete device drivers, such
as `espidfcpp::Switch` and `espidfcpp::Ds18b20`, live in `libespidfcpp`.

A project links at most one HAL implementation: `hal_stub` is the pin-free
implementation for host tests, while the firmware links no HAL implementation
and excludes `hal_stub` with `EXCLUDE_COMPONENTS` (set before `project()`).
`hal_hwsim` replaces only `hal_stub`'s WiFi driver source in the opt-in
`wifi_hwsim` project.

## Non-obvious contracts

- **Mirrored headers.** `hal_stub` mirrors the ESP-IDF headers that cannot be
  used on the `linux` target, so sources keep the ESP-IDF include spelling on
  both targets. `hal_stub/AGENTS.md` defines the contract.

## Tests

The pin-free stubs are covered by `tests/test-hal-stub/`. The `esp_timer` cases
are shared between `tests/esp_timer/stub/` (host) and `tests/esp_timer/board/`
(chip, flashed by its `test.py` driver). Read the test sources for what each
case pins.

Run them with
`./scripts/dev.py test-linux components/hal/tests/test-hal-stub` and
`./scripts/dev.py test-linux components/hal/tests/esp_timer/stub`, or the
on-target ones with `./scripts/dev.py test-esp32`.
