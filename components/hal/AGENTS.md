# The HAL layer

`components/hal/` holds the hardware abstraction shared by firmware and
host tests. Root guidance is in `../AGENTS.md`; layering rules are in the
`platform_layers` skill. `hal_stub/AGENTS.md` covers the mirrored ESP-IDF
headers.

## Components

| Component | Kind | Linked by | Provides |
|---|---|---|---|
| `hal_common` | header-only | everything | shared types and concepts |
| `hal_board` | `.cpp` | the firmware | real, GPIO-backed drivers |
| `hal_stub` | `.cpp` | host tests, simulator | pin-free software stubs |
| `hal_hwsim` | `.cpp` | opt-in `wifi_hwsim` | real Linux WiFi backend |

Low-level HAL drivers (switches, interrupts) live here, not in
`mcgowan/src/`, so host tests can swap them for deterministic stubs.
Higher-level device drivers such as `espidfcpp::Ds18b20` live in
`libespidfcpp`.

A project links **exactly one** implementation: `hal_board` and `hal_stub`
expose the same headers and define the same symbols, so each project
excludes the other with `EXCLUDE_COMPONENTS` (set before `project()`).
`hal_common` is never excluded.

## Non-obvious contracts

- **Header pair.** Each device the HAL still owns has shared vocabulary in
  `hal_common` (`hal/<device>_types.hpp`) and a same-named
  per-implementation header under `hal_board/` or `hal_stub/` that adds the
  concrete class. The two implementations cannot drift from the vocabulary or
  from each other. `hal/ds18b20_types.hpp` is vocabulary-only now: the
  DS18B20 driver lives in `espidfcpp::Ds18b20`.
- **Switches are poles, not push buttons.** A momentary button is a switch
  a caller closes and opens again. `SwitchCallback` is a move-only
  `std::move_only_function<void() noexcept>`: the `noexcept` is part of
  the ISR contract, and an empty callback unregisters. `set_interrupt()`
  marks its parameter `[[thermo::isr_safe]]`. The destructor calls
  `remove_interrupt()`, and `hal_board` asserts that the ISR is not still
  inside the callback — a handler entered during removal would read a
  destroyed switch, so the firmware aborts instead of proceeding.
- **`hal::Gpio` is a strong type.** Every wired device takes `Gpio`, not
  `int`: the constructor is `explicit` and `as_int()` is the only way out,
  so conversions are greppable. It stores `int`, not `gpio_num_t`,
  because `hal_common` builds on `linux`, where the driver header is
  absent; the cast lives in `hal_board` next to the driver call.
- **The HAL is semantics-free.** `SwitchState::kOn` means the pole is
  closed; edge detection, debouncing, and hold timing belong to callers.
- **LEDs are not HAL devices.** Their vocabulary and GPIO wrapper live in
  `libespidfcpp`; `logic::Board` owns the two LEDs and `LedTask` drives them.
- **The mode switch is two switches.** ESP-IDF has no DPDT notion, so
  `config_switch()` and `run_switch()` are independent `Switch`es and the
  pole mapping lives in `logic/mode_selection.hpp`: both on is invalid,
  both off is center/Off, one on selects Configure or Run. `set()` on the
  stub reproduces bad hardware.

- **WiFi is not a HAL device.** `espidfcpp::WifiRadio` owns the AP and the
  station; callers decide when each interface runs. `hal_stub` still mirrors
  the ESP-IDF WiFi driver and implements it in software so host tests of that
  wrapper need no radio.

- **Boards name their concrete types differently on purpose.**
  `hal_board::Board` and `hal_stub::BoardStub` never guess what is on the
  include path; code that must work with either takes `hal::BoardLike`.
- **The aggregate board is a thin shell.** It carries board-wide operations
  only: `init_all()` and wake-cause reporting. It owns no peripheral driver
  after the 1-Wire bus moved to `espidfcpp::Ds18b20`.
- **Wake-cause reporting is a board operation; deep sleep is not.** The
  vocabulary in `hal/sleep_types.hpp` is dependency-free because
  `esp_sleep.h` is not self-contained on `linux` and its wake-cause
  getter is unlinkable there; `WakeCause` mirrors ESP-IDF bit positions.
  `BoardLike` requires `sleep_get_wakeup_causes()`; entering deep sleep
  is provided by `thermo::espidfcpp::deep_sleep()` instead of the board.

## Tests

The implementation-free vocabulary is covered by `tests/test-hal-common/`,
the pin-free stubs by `tests/test-hal-stub/`. Hardware-backed devices have
on-target tests. The `esp_timer` cases are shared between
`tests/esp_timer/stub/` (host) and `tests/esp_timer/board/` (chip, flashed
by its `test.py` driver). Read the test sources for what each case pins.

Run them with
`./scripts/dev.py test-linux components/hal/tests/test-hal-common` and
`./scripts/dev.py test-linux components/hal/tests/test-hal-stub`, or the
on-target ones with `./scripts/dev.py test-esp32`.
