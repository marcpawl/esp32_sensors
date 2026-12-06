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
active-low to the GND bus. That does not match `espidfcpp::Switch`,
which reads active-high and enables an internal pull-down, so the
existing combination could never report a press. This plan rewires the
button active-high to the 3V3 net, matching `espidfcpp::Switch`, and
implements the firmware behaviour. `wokwi/Wokwi.md` currently documents
the button as active-low with an internal pull-up; that text is updated
too.

Decisions agreed during the interview:

- **Input:** GPIO 15, active-high, internal pull-down.
- **Unit-test pins:** spare pins used by the GPIO wrapper cases live in
  the shared `hal_common` pin map under a clearly marked test-only group.
  They must never be connected on the physical board or in Wokwi.
- **Gesture window:** only during Configure mode. The timer starts at
  entry to `Application::configure_state()`, after the existing 500 ms
  debounce in `initialize_state()`.
- **Hold continuity:** the button must be down continuously from
  Configure-mode entry. A release before the gesture has armed cancels it
  permanently for this boot; a later press does nothing. The gesture arms
  only when a pressed sample is seen at or after the deadline, so a
  release the poller never observed as a completed hold never resets.
- **No interrupt:** the button is polled at `configure_state()` entry, at
  the setup checkpoints, and every 200 ms in the loop. An interrupt would
  catch a release-and-re-press that fits between two samples, but it
  would be the firmware's first production `set_interrupt()` use and its
  non-IRAM `std::move_only_function` would run during boot flash
  activity. The fail-closed rule already prevents a short press from
  resetting, and the only missed case still needs a long, deliberate
  hold. If exactness is ever required, use a 32-bit atomic release latch
  owned by `logic::Board` and consumed by the gesture; a
  `std::atomic<bool>` is not guaranteed lock-free on Xtensa.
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

- [x] Add a clearly separated test-only group to
  `components/hal/hal_common/include/hal/pin_map.hpp`:
  - `kSoftSwitch1{5}` and `kSoftSwitch2{18}`;
  - `kSoftLed1{6}` and `kSoftLed2{7}`.
  Put them in `thermo::pins::test`. Document them as spare,
  output-capable pins used only by the unit tests and never connected on
  physical or Wokwi hardware.
- [x] Do not add a converting constructor to `espidfcpp::Gpio`. It is a
  production strong type, and teaching it about `hal::Gpio` for a test
  would let two same-named pin types interconvert. Convert once at the
  test boundary instead:
  ```cpp
  constexpr gpio_num_t kTestGpio =
      static_cast<gpio_num_t>(thermo::pins::test::kSoftSwitch1.as_int());
  ```
  `hal/pin_map.hpp` is reachable because `libespidfcpp` publicly requires
  `hal_common`.
- [x] Do not add the test pins to `BoardPins`, `wokwi/diagram.json`, or
  the physical wiring documentation; they are a unit-test resource only.
- [x] Replace the hard-coded pins in the GPIO wrapper cases with the new
  constants:
  - `src/test_switch.cpp` uses
    `thermo::pins::test::kSoftSwitch1/2` instead of 5 and 18;
  - `src/test_led.cpp` uses `thermo::pins::test::kSoftLed1/2` instead of
    6 and 7;
  - `src/test_interrupt_handle.cpp` uses the switch pins for its two ISR
    sources, so it cannot drift from them.
- [x] Keep a `gpio_num_t` local only where the ESP-IDF API needs one, and
  derive it from the shared map with `as_int()` (the `hal::Gpio` type)
  rather than repeating the number. Where a case needs an
  `espidfcpp::Gpio` for the wrapper under test, build it from the same
  local, not from a second literal.

**Definition of done:** all four test pins are named once in the shared
pin map and marked test-only, every GPIO wrapper case refers to that map,
no test-local pin number duplicates remain, and the host and chip builds
pass.

### Bucket 2 — Pin map, board accessor, and Wokwi wiring

- [x] Add `kResetButton{GPIO_NUM_15}` to
  `components/logic/liblogic/include/logic/pin_map.hpp`, documented as the
  factory-reset input (active-high, internal pull-down).
- [x] Add `kResetButton{15}` to
  `components/hal/hal_common/include/hal/pin_map.hpp` so the hardware pin
  map stays complete. That map uses `hal::Gpio`, which takes an `int`.
- [x] In `components/logic/liblogic/include/logic/board.hpp`, add a
  `Switch reset_button_{logic::pins::kResetButton};` member with mutable
  and const `reset_button()` accessors. Declare it after `switch_run_` so
  the in-class initializer matches the constructor's initializer-list
  order. While editing the constructor, replace the hard-coded
  `GPIO_NUM_1` / `GPIO_NUM_2` with `logic::pins::kSwitchConfig` /
  `logic::pins::kSwitchRun`.
- [x] Rewire `wokwi/diagram.json` so `sw_restore:2.l` connects to
  `esp:3V3.1`. The left-hand junctions `j_red`, `j_green`, and `j_gnd`
  are the LED-return (GND) bus, not 3V3, so do not reuse them. Remove
  the now-unused `j_restore` junction and its connections.
- [x] Update the RESTORE row and wiring paragraph in `wokwi/Wokwi.md` to
  active-high and internal pull-down.
- [x] Fix the stale `espidfcpp::Switch` class comment in
  `components/espidfcpp/libespidfcpp/include/espidfcpp/switch.hpp` that
  says the switch is "wired (with a pull-up)"; the implementation
  enables a pull-down and both the mode-sense and reset inputs are
  active-high.
- [x] Add a host case (for example in `test_led_runner.cpp`, which
  already builds a `logic::Board`) that drives `board.reset_button()`
  through `espidfcpp::SoftSwitch` and asserts `read()` follows the pin,
  so a wrong pin or a missing accessor cannot pass on compilation alone.

**Definition of done:** the host test build and the chip build both
compile with the new board member, the new host case proves
`board.reset_button()` follows its pin, the Wokwi diagram has no wire
from `sw_restore` to the GND bus, and `wokwi/Wokwi.md` describes the
active-high wiring.

### Bucket 3 — Pure hold gesture state machine

- [x] Add a header-only, ESP-IDF-free
  `components/logic/liblogic/include/logic/reset_gesture.hpp`.
- [x] Provide `enum class ResetGestureAction : std::uint8_t { kNone,
  kReset }` and a `ResetGesture` class with this behaviour:
  - The required hold duration is injected through the constructor
    (no hard-coded 10 s), so the application can pass 9.5 s while the
    tests can use any value.
  - All timestamps are `std::chrono::milliseconds` values supplied by the
    caller; the class never reads a clock, so it stays host-testable.
  - `start(pressed, now)` enters `kCounting` only when `pressed` is true;
    otherwise it enters a terminal cancelled state.
  - `update(pressed, now)` in `kCounting` cancels permanently when the
    button is released, regardless of when that sample arrives.
  - `update(pressed, now)` in `kCounting` moves to `kArmed` only when
    the sample is pressed and `now - start >= hold duration`.
  - A released sample at or after the deadline, with no earlier armed
    transition, cancels instead of triggering. This is deliberate
    fail-closed behaviour: the button is polled, and a destructive
    reset must never be inferred from a hold the class did not observe
    at or after the deadline.
  - In `kArmed`, any further `update()` with the button still pressed
    returns `kNone`; the first released update returns `kReset` exactly
    once and moves to a terminal done state.
  - `active()` is true while counting or armed; `armed()` is true only
    while armed.
- [x] List the header in the `target_sources` header set in
  `components/logic/liblogic/CMakeLists.txt`.
- [x] Add `components/logic/tests/liblogictestcases/test_reset_gesture.cpp`
  and include it in `test_srcs` in that test project's `CMakeLists.txt`.

Host tests must cover:

- not pressed at entry, then pressed later: never resets;
- pressed at entry and released just before the hold duration: cancels
  and never resets, even after a later full-duration hold;
- pressed continuously and still held at the deadline: no action;
- pressed continuously, with a pressed sample at the deadline, then
  released after it: exactly one `kReset`, then no further actions;
- first update arrives after the deadline with the button already
  released: cancels and never resets;
- first update arrives after the deadline with the button still pressed:
  arms, and a later release resets once;
- `active()` and `armed()` match each phase;
- a case constructs `ResetGesture{9.5s}`, supplies a pressed sample at
  9.5 s and a release after it, and expects the reset, pinning the
  10 s − 500 ms split at the integration boundary.

Polling cannot tell a release-and-repress between two samples. The class
therefore never infers a hold it did not observe at or after the
deadline. The 200 ms loop and the setup checkpoints keep the unobserved
window small; a release just before the deadline may require the user to
hold slightly longer, which matches "10 s or more".

**Definition of done:** the new host cases pass on the `linux` target and
the suite still builds for the chip target.

### Bucket 4 — Keep Wi-Fi credentials in RAM only

- [x] In `components/espidfcpp/libespidfcpp/src/wifi.cpp`, call
  `esp_wifi_set_storage(WIFI_STORAGE_RAM)` after `esp_wifi_init()` and
  before the driver is started or configured in `WifiRadio::init()`. Log
  and abort on failure, matching the existing init-error policy. Call it
  on every `init()` that reaches `esp_wifi_init()` (including after a
  `deinit`), not only on the first process initialisation, and confirm
  on the chip that the driver accepts the repeated call; the host stub
  cannot prove that.
- [x] Mirror `wifi_storage_t` and its `WIFI_STORAGE_FLASH` /
  `WIFI_STORAGE_RAM` values in the host fake in
  `components/hal/hal_stub/include/esp_wifi.h`, and declare
  `esp_wifi_set_storage` there.
- [x] Record `set_storage_calls`, the last requested `wifi_storage_t`,
  `set_storage_order`, and `init_order` in `thermo::wifi_stub::State` in
  `components/hal/hal_stub/include/hal_stub/esp_wifi_stub.hpp`, implement
  the call in `components/hal/hal_stub/wifi_driver_stub.cpp`, and reset
  them in the stub's `reset()`.
- [x] Extend the Wi-Fi wrapper cases in `src/test_wifi.cpp` that already
  drive `WifiRadio::init()` to assert storage is requested with
  `WIFI_STORAGE_RAM` and that `init_order < set_storage_order`.

**Definition of done:** the host Wi-Fi tests pass and the chip build
compiles with the new driver call.

### Bucket 5 — Integrate the gesture into Configure mode

- [x] In `components/logic/liblogic/src/application.cpp`, include
  `logic/reset_gesture.hpp` and `espidfcpp/nvs.hpp` normally, and
  `nvs_flash.h` behind the repository's diagnostic pragmas.
- [x] Extract the existing 500 ms debounce into a named
  `constexpr std::chrono::milliseconds kBootDebounceDelay{500}` used by
  `initialize_state()`, and add
  `constexpr std::chrono::milliseconds kResetHoldTime =
  std::chrono::seconds{10} - kBootDebounceDelay` (9.5 s).
- [x] At the top of `Application::configure_state()`, record the start
  time, construct a `ResetGesture{kResetHoldTime}`, and call
  `start(board_.reset_button().read() == SwitchState::kOn, start)`.
- [x] Replace the existing unconditional
  `led_task_.set_state(LedState::kConfig)` at the top of
  `configure_state()` with a gesture-aware expression: `kConfig_reset`
  while `active()`, otherwise `kConfig`. There is no later `kConfig`
  assignment to replace.
- [x] At the end of `initialize_state()`, after `update_mode()`, if
  `mode_ == Mode::kConfigure` and
  `board_.reset_button().read() == SwitchState::kOn`, set
  `LedState::kConfig_reset`, so the reset indication covers the tail of
  the boot debounce as well as the rest of the hold. `configure_state()`
  re-asserts it from the gesture.
- [x] Call `update()` at the setup checkpoints before the loop (after
  `wait_until_ap_ready()` and after `http_server_.start()`) as well as
  in the loop, so a release during setup is observed before the 9.5 s
  deadline. The first checkpoint can never return `kReset`, because no
  earlier sample could have armed the gesture; it at most arms, cancels,
  or stays counting. The reset sequence therefore runs only from the
  post-`http_server_.start()` checkpoint or the loop, where
  `configuration_web` and the running server exist.
  Handle a `kReset` result at that checkpoint exactly as in the loop.
  Use
  `std::chrono::duration_cast<std::chrono::milliseconds>(
  std::chrono::steady_clock::now().time_since_epoch())` for timestamps.
- [x] In the existing 200 ms loop, sample the button and call `update()`
  first. If it returns `kReset`, run the reset sequence below;
  otherwise set the LED state from `active()` and then run the existing
  `reboot_requested()` and mode-change checks unchanged.
- [x] On `kReset`, run this sequence and abort on any failure:
  1. set `kConfig_reset` and log the request;
  2. `configuration_web.cancel_test()`;
  3. `http_server_.stop()`; abort unless it returns `ESP_OK`;
  4. `wifi_radio_.disarm_ap_monitor()`;
  5. `wifi_radio_.stop_station()` and then `wifi_radio_.stop_ap()`;
  6. `espidfcpp::Nvs<espidfcpp::NvsMode::ReadWrite>::deinit_nvs_flash()`;
  7. `nvs_flash_erase()`;
  8. `logic::reboot()`.
- [x] Do not change Run mode, Off mode, or the normal save/reboot path.

The timer starts at `configure_state()` entry, as agreed, but the
required hold inside Configure mode is 9.5 s because the 500 ms boot
debounce already counts toward the user-visible 10 s. The setup steps
are sampled at the checkpoints, but `wait_until_ap_ready()` alone may
block for up to 5 s, so the first post-start sample can be late. The
fail-closed gesture rule is what keeps that safe: a late sample that
sees the button released cancels, so a short press can never become a
reset. Once setup is complete, the 200 ms loop keeps the sampling window
small. No `nvs_flash_init()` follows the erase: `logic::reboot()`
restarts immediately, and the next boot's `init_nvs_flash_once()`
re-initialises NVS.

**Definition of done:** the firmware builds for both host and chip, a
short press at boot in Configure mode leaves settings unchanged and
returns the LED to `kConfig` after release, and a hold of more than 10 s
from boot followed by release reaches the erase-and-reboot sequence
exactly once.

### Bucket 6 — Specification, Wokwi behaviour, backlog, and on-target check

- [x] Add the GPIO 15 row to `doc/Specification.md` §2.4:
  factory-reset button, active-high, internal pull-down.
- [x] Add the factory-restore gesture to §3.2 as a new numbered step:
  continuous hold from Configure-mode entry, `LedState::kConfig_reset`
  while the hold is active, armed after 10 s minus the 500 ms boot
  debounce (9.5 s inside Configure mode), erase and reboot on release,
  cancelled by an earlier release.
- [x] Add a note to §5.2 that the gesture erases the whole NVS partition,
  not only the `thermo_cfg` namespace.
- [x] Update `wokwi/Wokwi.md`: the "planned behaviour" blockquote
  becomes the implemented behaviour, and the text states the
  release-to-confirm rule and the LED indication. Bucket 2 already
  updates the wiring row and prose paragraph.
- [x] Remove the completed "Factory restore from the RESTORE button" entry
  from `BACKLOG.md`.
- [ ] Build and flash `mcgowan`, then verify on target:
  - first change a persistent setting through the web page (for example
    `dev_name`) so the wipe is observable;
  - mode switch in CONFIG, restart the board with RESTORE already held,
    keep holding for more than 10 s, then release: the board reboots
    with the changed setting back at its built-in default;
  - hold RESTORE from boot for a few seconds and release: no reset and
    the changed setting survives;
  - press RESTORE only after Configure mode is already running and hold:
    no reset;
  - normal Configure-mode save and connectivity test still work.

**Definition of done:** the specification and Wokwi guide match the
implemented behaviour, the backlog entry is gone, and the five on-target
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

### Bucket 4 — `esp_wifi_set_storage()` ordering

- **What changed:** the plan called `esp_wifi_set_storage()` before
  `esp_wifi_init()`; the implementation calls it after, and the test
  asserts `init_order < set_storage_order`.
- **Why:** ESP-IDF documents `ESP_ERR_WIFI_NOT_INIT` for that call and
  its own examples call it after `esp_wifi_init()`. The host fake would
  accept either order, so the plan's order would only fail on the chip.
- **Resolution:** the call sits immediately after a successful
  `esp_wifi_init()` and before the driver starts or is configured; the
  Bucket 4 text and the ordering assertion are corrected.

### Bucket 5 — LED refresh at the setup checkpoints

- **What changed:** the implementation also sets the LED from
  `active()` after each setup checkpoint, not only at entry and in the
  loop.
- **Why:** a release during the AP wait is observed at the checkpoint;
  without the refresh the LED would stay `kConfig_reset` until the first
  loop iteration.
- **Resolution:** the checkpoint refreshes are added. They do not change
  the reset decision, only how quickly the indication reflects a cancel.
