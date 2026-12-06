# Reset button factory restore

## Goal

A deployed device with lost or misconfigured credentials — or a retired
device being prepared for disposal — can be returned to factory defaults
without the web page or a serial connection, by holding the GPIO 15 reset
button from boot in Configure mode and releasing it after 10 seconds.

## Core decision

Whether the reset gesture is detected safely and narrowly at boot —
continuous hold from Configure-mode entry for a 10 s total including the
boot debounce, armed at that deadline, executed on release — and whether
it performs a whole-partition NVS erase with Wi-Fi stopped and
credentials kept in RAM, without changing normal Configure-mode
behaviour.

## Background

The active firmware path is:

- `mcgowan/src/main.cpp` constructs `logic::Board` and `logic::Application`;
- `Application::application_main()` calls `initialize_state()`, which
  debounces for 500 ms and then reads the mode switch;
- `Application::configure_state()` runs Configure mode: it reads
  `ConfigurationData`, starts the Wi-Fi AP and station, starts the HTTP
  server on port 8080, sets `LedState::kConfig`, and polls the mode switch
  every 200 ms.

There is no reset button in the active board abstraction today. The
Wokwi project already has a `RESTORE` button on GPIO 15, but it is wired
active-low to GND with an internal pull-up. This plan changes it to
active-high to 3V3 with an internal pull-down, matching
`espidfcpp::Switch`, and implements the firmware behaviour.

Decisions agreed during the interview:

- **Input:** GPIO 15, active-high, internal pull-down.
- **Unit-test pins:** spare pins used by the GPIO wrapper cases live in
  the shared `hal_common` pin map under a clearly marked test-only group.
  They must never be connected on the physical board or in Wokwi.
- **Gesture window:** only during Configure mode. The timer starts at
  entry to `Application::configure_state()`, after the existing 500 ms
  debounce in `initialize_state()`.
- **Hold continuity:** the button must be down continuously from
  Configure-mode entry. Releasing before the threshold cancels the
  gesture permanently for this boot; a later press does nothing.
- **Threshold:** the wait inside `configure_state()` is 10 s minus the
  500 ms boot debounce, so the deadline is 9.5 s after Configure-mode
  entry and the user-visible hold is 10 s or more. At that deadline the
  gesture arms but does not act. Releasing an armed gesture erases and
  reboots, so holding indefinitely never causes repeated resets.
- **Erase scope:** the whole NVS partition (`nvs_flash_erase()`), not just
  the `thermo_cfg` namespace.
- **Erase failure:** log and `abort()`; no silent fallback.
- **Teardown:** cancel the connectivity test, stop the HTTP server,
  disarm the AP monitor, stop the station and AP, then deinit NVS before
  erasing.
- **Wi-Fi credentials:** keep them in RAM only, so the driver never
  persists a second copy in NVS.
- **Post-reset boot:** built-in defaults recreated by the existing read
  path on the next boot.
- **Feedback:** `LedState::kConfig_reset` while the gesture is active
  (counting or armed), `LedState::kConfig` when it is not.
- **Documentation:** update `doc/Specification.md`, `wokwi/Wokwi.md`, and
  remove the completed entry from `BACKLOG.md`.

## Buckets

### Bucket 1 — Unit-test pins in the shared pin map

The GPIO wrapper cases live in `libespidfcpptestcases` (layer 3). They
cannot include `logic/pin_map.hpp` (layer 4), but they can include the
shared `hal_common` map (`hal/pin_map.hpp`, layer 1), so the test pins
belong there.

- [ ] Add a clearly separated test-only group to
  `components/hal/hal_common/include/hal/pin_map.hpp`:
  - `kSoftSwitch1{5}` and `kSoftSwitch2{18}`;
  - `kSoftLed1{6}` and `kSoftLed2{7}`.
  Put them in `thermo::pins::test`. Document them as spare,
  output-capable pins used only by the unit tests and never connected on
  physical or Wokwi hardware.
- [ ] Add a `constexpr explicit Gpio(hal::Gpio gpio)` constructor to
  `components/espidfcpp/libespidfcpp/include/espidfcpp/gpio.hpp`, with
  `#include "hal/gpio.hpp"`, converting with
  `static_cast<gpio_num_t>(gpio.as_int())`. `hal_common` is already a
  public requirement of `libespidfcpp`.
- [ ] Do not add the test pins to `BoardPins`, `wokwi/diagram.json`, or
  the physical wiring documentation; they are a unit-test resource only.
- [ ] Replace the hard-coded pins in the GPIO wrapper cases with the new
  constants:
  - `src/test_switch.cpp` uses
    `thermo::pins::test::kSoftSwitch1/2` instead of 5 and 18;
  - `src/test_led.cpp` uses `thermo::pins::test::kSoftLed1/2` instead of
    6 and 7;
  - `src/test_interrupt_handle.cpp` uses the switch pins for its two ISR
    sources, so it cannot drift from them.
- [ ] Keep a `gpio_num_t` local only where the ESP-IDF API needs one, and
  derive it with `as_gpio_num_t()` rather than repeating the number.

**Definition of done:** all four test pins are named once in the shared
pin map and marked test-only, every GPIO wrapper case refers to that map,
no test-local pin number duplicates remain, and the host and chip builds
pass.

### Bucket 2 — Pin map, board accessor, and Wokwi wiring

- [ ] Add `kResetButton{GPIO_NUM_15}` to
  `components/logic/liblogic/include/logic/pin_map.hpp`, documented as the
  factory-reset input (active-high, internal pull-down).
- [ ] Add `kResetButton{15}` to
  `components/hal/hal_common/include/hal/pin_map.hpp` so the hardware pin
  map stays complete. That map uses `hal::Gpio`, which takes an `int`.
- [ ] In `components/logic/liblogic/include/logic/board.hpp`, add a
  `Switch reset_button_{logic::pins::kResetButton};` member with mutable
  and const `reset_button()` accessors. While editing the constructor,
  replace the hard-coded `GPIO_NUM_1` / `GPIO_NUM_2` with
  `logic::pins::kSwitchConfig` / `logic::pins::kSwitchRun`.
- [ ] Rewire `wokwi/diagram.json` so `sw_restore` connects to 3V3 instead
  of the GND bus, and remove the now-unused `j_restore` junction and its
  connections.
- [ ] Update the RESTORE row and wiring paragraph in `wokwi/Wokwi.md` to
  active-high and internal pull-down.

**Definition of done:** the host test build and the chip build both
compile with the new board member, the Wokwi diagram has no wire to GND
from `sw_restore`, and `wokwi/Wokwi.md` describes the active-high wiring.

### Bucket 3 — Pure hold gesture state machine

- [ ] Add a header-only, ESP-IDF-free
  `components/logic/liblogic/include/logic/reset_gesture.hpp`.
- [ ] Provide `ResetGestureAction { kNone, kReset }` and a
  `ResetGesture` class with this behaviour:
  - The required hold duration is injected through the constructor
    (no hard-coded 10 s), so the application can pass 9.5 s while the
    tests can use any value.
  - All timestamps are `std::chrono::milliseconds` values supplied by the
    caller; the class never reads a clock, so it stays host-testable.
  - `start(pressed, now)` enters `kCounting` only when `pressed` is true;
    otherwise it enters a terminal cancelled state.
  - `update(pressed, now)` in `kCounting` cancels permanently when the
    button is released before the hold duration.
  - `update(pressed, now)` in `kCounting` moves to `kArmed` when
    `now - start >= hold duration`.
  - In the same `update()` call that reaches the threshold, a released
    button still arms and triggers, so a poll that lands after the hold
    has ended is not lost.
  - In `kArmed`, any further `update()` with the button still pressed
    returns `kNone`; the first released update returns `kReset` exactly
    once and moves to a terminal done state.
  - `active()` is true while counting or armed; `armed()` is true only
    while armed.
- [ ] List the header in the `target_sources` header set in
  `components/logic/liblogic/CMakeLists.txt`.
- [ ] Add `components/logic/tests/liblogictestcases/test_reset_gesture.cpp`
  and include it in `test_srcs` in that test project's `CMakeLists.txt`.

Host tests must cover:

- not pressed at entry, then pressed later: never resets;
- pressed at entry and released just before the hold duration: cancels
  and never resets, even after a later full-duration hold;
- pressed continuously and still held at the deadline: no action;
- pressed continuously, then released after the deadline: exactly one
  `kReset`, then no further actions;
- first update arrives after the deadline with the button already
  released: resets once;
- `active()` and `armed()` match each phase;
- the application's 9.5 s / 10 s split is covered by a case that holds
  for 9.5 s from Configure-mode entry and expects the reset.

**Definition of done:** the new host cases pass on the `linux` target and
the suite still builds for the chip target.

### Bucket 4 — Keep Wi-Fi credentials in RAM only

- [ ] In `components/espidfcpp/libespidfcpp/src/wifi.cpp`, call
  `esp_wifi_set_storage(WIFI_STORAGE_RAM)` before `esp_wifi_init()` in
  `WifiRadio::init()`. Log and abort on failure, matching the existing
  init-error policy.
- [ ] Mirror `wifi_storage_t` and its `WIFI_STORAGE_FLASH` /
  `WIFI_STORAGE_RAM` values in the host fake in
  `components/hal/hal_stub/include/esp_wifi.h`, and declare
  `esp_wifi_set_storage` there.
- [ ] Record `set_storage_calls`, the last requested `wifi_storage_t`,
  `set_storage_order`, and `init_order` in `thermo::wifi_stub::State` in
  `components/hal/hal_stub/include/hal_stub/esp_wifi_stub.hpp`, implement
  the call in `components/hal/hal_stub/wifi_driver_stub.cpp`, and reset
  them in the stub's `reset()`.
- [ ] Extend the Wi-Fi wrapper test that already drives `WifiRadio::init()`
  to assert storage is requested with `WIFI_STORAGE_RAM` and that
  `set_storage_order < init_order`.

**Definition of done:** the host Wi-Fi tests pass and the chip build
compiles with the new driver call.

### Bucket 5 — Integrate the gesture into Configure mode

- [ ] In `components/logic/liblogic/src/application.cpp`, include
  `logic/reset_gesture.hpp`, `espidfcpp/nvs.hpp`, and `nvs_flash.h`
  behind the repository's diagnostic pragmas.
- [ ] Extract the existing 500 ms debounce into a named
  `constexpr std::chrono::milliseconds kBootDebounceDelay{500}` used by
  `initialize_state()`, and add
  `constexpr std::chrono::milliseconds kResetHoldTime =
  std::chrono::seconds{10} - kBootDebounceDelay` (9.5 s).
- [ ] At the top of `Application::configure_state()`, record the start
  time, construct a `ResetGesture{kResetHoldTime}`, and call
  `start(board_.reset_button().read() == SwitchState::kOn, start)`.
- [ ] Set the LED state from the gesture immediately at
  `configure_state()` entry, and replace the unconditional
  `led_task_.set_state(LedState::kConfig)` after server start with the
  same gesture-aware expression, so `kConfig_reset` covers the whole
  hold instead of starting only when the server is ready.
- [ ] Call `update()` at the setup checkpoints before the loop (after
  `wait_until_ap_ready()` and after `http_server_.start()`) as well as
  in the loop, so a release during setup is observed before the 9.5 s
  deadline. Use
  `std::chrono::duration_cast<std::chrono::milliseconds>(
  std::chrono::steady_clock::now().time_since_epoch())` for timestamps.
- [ ] In the existing 200 ms loop, sample the button and call `update()`
  first. If it returns `kReset`, run the reset sequence below;
  otherwise set the LED state from `active()` and then run the existing
  `reboot_requested()` and mode-change checks unchanged.
- [ ] On `kReset`, run this sequence and abort on any failure:
  1. set `kConfig_reset` and log the request;
  2. `configuration_web.cancel_test()`;
  3. `http_server_.stop()`;
  4. `wifi_radio_.disarm_ap_monitor()`;
  5. `wifi_radio_.stop_station()` and then `wifi_radio_.stop_ap()`;
  6. `espidfcpp::Nvs<espidfcpp::NvsMode::ReadWrite>::deinit_nvs_flash()`;
  7. `nvs_flash_erase()`;
  8. `logic::reboot()`.
- [ ] Do not change Run mode, Off mode, or the normal save/reboot path.

The timer starts at `configure_state()` entry, as agreed, but the
required hold inside Configure mode is 9.5 s because the 500 ms boot
debounce already counts toward the user-visible 10 s. The setup steps
before the loop are short and are also sampled, so an early release
during setup is still detected as a release. No `nvs_flash_init()`
follows the erase: `logic::reboot()` restarts immediately, and the next
boot's `init_nvs_flash_once()` re-initialises NVS.

**Definition of done:** the firmware builds for both host and chip, a
short press in Configure mode leaves settings and the LED unchanged, and
a hold of 10 s or more from boot followed by release reaches the
erase-and-reboot sequence exactly once.

### Bucket 6 — Specification, Wokwi behaviour, backlog, and on-target check

- [ ] Add the GPIO 15 row to `doc/Specification.md` §2.4:
  factory-reset button, active-high, internal pull-down.
- [ ] Add the factory-restore gesture to §3.2 as a new numbered step:
  continuous hold from Configure-mode entry, armed after 10 s minus the
  500 ms boot debounce (9.5 s inside Configure mode), erase and reboot on
  release, cancelled by an earlier release.
- [ ] Add a note to §5.2 that the gesture erases the whole NVS partition,
  not only the `thermo_cfg` namespace.
- [ ] Update `wokwi/Wokwi.md` from "planned, not implemented" to the
  implemented behaviour, including the release-to-confirm rule.
- [ ] Remove the completed "Factory restore from the RESTORE button" entry
  from `BACKLOG.md`.
- [ ] Build and flash `mcgowan`, then verify on target:
  - mode switch in CONFIG, hold RESTORE for more than 10 s and release:
    NVS is wiped and the board reboots with built-in defaults;
  - short press: no reset;
  - press started after Configure mode is already running: no reset;
  - normal Configure-mode save and connectivity test still work.

**Definition of done:** the specification and Wokwi guide match the
implemented behaviour, the backlog entry is gone, and the four on-target
checks are reported in the bucket summary.

## Verification

Run the repository quality gates from the `quality_checks` skill before
each commit. The focused commands are:

```bash
./scripts/dev.py test-linux unit-tests/unit-tests-linux
./scripts/dev.py build mcgowan
./scripts/dev.py build unit-tests/unit-tests-esp32
```

Then flash and run the on-target check for Bucket 6.

## Deviations
