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

Hardware drivers live here, not in `mcgowan/src/`, so host tests can swap
them for deterministic stubs.

A project links **exactly one** implementation: `hal_board` and `hal_stub`
expose the same headers and define the same symbols, so each project
excludes the other with `EXCLUDE_COMPONENTS` (set before `project()`).
`hal_common` is never excluded.

## Non-obvious contracts

- **Header pair.** Every device has shared vocabulary in `hal_common`
  (`hal/<device>_types.hpp`) and a same-named per-implementation header
  under `hal_board/` or `hal_stub/` that adds the concrete class. The two
  implementations cannot drift from the vocabulary or from each other.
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
- **1-Wire returns fixed-capacity lists.** `RomIdList` and `ReadingList`
  are `utility::static_vector`s with `kMaxSensors` slots, so reads never
  allocate. More devices than capacity aborts rather than dropping one.
- **WiFi AP and station are independent.** Both can run at once, callers
  own retry policy, and an empty station SSID is rejected with
  `ESP_ERR_INVALID_ARG`. The stub adds observation accessors for tests.
- **Linux WiFi has an opt-in second backend.** `hal_hwsim` replaces only
  `hal_stub`'s WiFi driver source when `THERMO_WIFI_BACKEND=HWSIM`. The
  stub still supplies its mirrored headers and all other devices, so
  normal projects keep the deterministic driver.
- **Boards name their concrete types differently on purpose.**
  `hal_board::Board` and `hal_stub::BoardStub` never guess what is on the
  include path; code that must work with either takes `hal::BoardLike`.
  The concept checks board-wide operations and device accessors, but no
  longer requires nested device-type aliases.
- **The aggregate board owns its HAL devices,** WiFi included.
  `init_all()` initializes the radio last and never starts the AP or the
  station; the caller decides.
- **Deep sleep is a board operation, not a device.** The vocabulary in
  `hal/sleep_types.hpp` is dependency-free because `esp_sleep.h` is not
  self-contained on `linux` and its wake-cause getter is unlinkable
  there; `WakeCause` mirrors ESP-IDF bit positions. `hal_board`'s
  `deep_sleep_start()` is `[[noreturn]]`, while the stub records the
  duration and **returns**. `BoardLike` can therefore require only that
  the call is well-formed, and no caller may rely on sleep returning;
  that asymmetry is what makes sleep/backoff host-testable.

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
