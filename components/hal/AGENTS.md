# The HAL layer

Linux test implementation of esp-idf functions that are not
defined for the linux test platform.

Test doubles replace the actual fuctions.

## Components

| Component | Kind | Linked by | Provides |
|---|---|---|---|
| `hal_stub` | `.cpp` | host tests, simulator | pin-free software stubs |
| `hal_hwsim` | `.cpp` | opt-in `wifi_hwsim` | real Linux WiFi backend |


## Non-obvious contracts

- **Switches are poles, not push buttons.** A momentary button is a switch
  a caller closes and opens again. `SwitchCallback` is a move-only
  `std::move_only_function<void() noexcept>`: the `noexcept` is part of
  the ISR contract, and an empty callback unregisters. `set_interrupt()`
  marks its parameter `[[thermo::isr_safe]]`. The destructor calls
  `remove_interrupt()`, and `espidfcpp::Switch` asserts that the ISR is not
  still inside the callback — a handler entered during removal would read a
  destroyed switch, so the firmware aborts instead of proceeding.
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


## Tests

The pin-free stubs by `tests/test-hal-stub/`. The `esp_timer` cases are shared
between `tests/esp_timer/stub/` (host) and `tests/esp_timer/board/` (chip,
flashed by its `test.py` driver). Read the test sources for what each case
pins.

Run them with
`./scripts/dev.py test-linux components/hal/tests/test-hal-stub`, or the
on-target ones with `./scripts/dev.py test-esp32`.
