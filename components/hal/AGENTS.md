# The HAL shims

`components/hal/` holds the host-side Linux implementations of the ESP-IDF
APIs the distribution does not provide. Root guidance is in `../AGENTS.md`;
layer positions, platform rules, and dependency edges are in
`.opencode/skills/platform_layers/SKILL.md`. `hal_stub/AGENTS.md` covers the
mirrored ESP-IDF headers.

## Components

| Component | Kind | Provides |
|---|---|---|
| `hal_stub` | `.cpp` | pin-free software stubs |
| `hal_hwsim` | `.cpp` | real Linux WiFi backend |

The HAL is a host-side ESP-IDF shim layer; the concrete device drivers, such
as `espidfcpp::Switch` and `espidfcpp::Ds18b20`, live in `libespidfcpp`.
Which shim a project links is recorded in the `platform_layers` skill.

## Non-obvious contracts

- **Mirrored headers.** `hal_stub` mirrors the ESP-IDF headers that cannot be
  used on the `linux` target, so sources keep the ESP-IDF include spelling on
  both targets. `hal_stub/AGENTS.md` defines the contract.

## Tests

The pin-free stubs are covered by `tests/test-hal-stub/`, including the HTTPS
OTA model (`ota_stub.cpp`):

- scripted results and call counts;
- requested-URL recording;
- argument validation;
- reset.

The `esp_timer` cases are shared between `tests/esp_timer/stub/` (host) and
`tests/esp_timer/board/` (chip, flashed by its `test.py` driver). Read the test
sources for what each case pins.

Run them with
`./scripts/dev.py test-linux components/hal/tests/test-hal-stub` and
`./scripts/dev.py test-linux components/hal/tests/esp_timer/stub`, or the
on-target ones with `./scripts/dev.py test-esp32`.
