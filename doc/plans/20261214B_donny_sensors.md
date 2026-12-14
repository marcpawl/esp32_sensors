# Donny simulated temperature sensors

**Goal.** `donny` presents a controllable 1-Wire bus of DS18B20 temperature
sensors, so the unmodified application discovers those sensors and reads the
temperatures the operator sets from the `donny.py` console, with the sensor
set shown in the Board pane.

**Core decision.** The fake sensors live in `hal_stub`, behind a virtual
DS18B20 bus on the open-drain 1-Wire pin; `espidfcpp` stays untouched. A
mirrored `esp_rom_sys.h` in `hal_stub` redirects the
driver's `esp_rom_delay_us()` bit-slot delays into virtual time, so the
unchanged `Ds18b20` wrapper bit-bangs the fake bus. The operator types a
one- or two-digit hex number, deterministically padded to two uppercase hex
digits, which becomes the serial byte of a stable 8-byte ROM ID; the console
protocol carries the full staged sensor set, and the Board pane displays each
device ID with the operator's two hex digits bolded.

## Background

- `scripts/donny.py` drives `donny.elf` over a line-based JSON console:
  `MODEL <json>` snapshots on stdout and one JSON document per line on stdin.
  Its curses TUI has Board, Settings, Console, and Commands panes; the Board
  pane renders the most recent model through `render_model()`, which already
  orders a `sensors` key after the LEDs.
- `BoardSimulator` (`components/simulator/libsimulator/include/simulator/`
  `board_simulator.hpp`) derives from `logic::Board`, which owns
  `espidfcpp::Ds18b20 sensors_`. No fake sensor data exists today:
  `Ds18b20::read()` bit-bangs `hal_stub`'s GPIO model, so the bus is always
  empty.
- `espidfcpp` is out of scope: neither `components/espidfcpp/` sources nor
  `components/espidfcpp/tests/` change.
- `hal_stub` already has host-only test controls in
  `components/hal/hal_stub/include/hal_stub/temperature_sensor_stub.hpp` for
  the on-chip temperature sensor, and it mirrors the `driver/gpio.h` API.
  `components/espidfcpp/libespidfcpp/CMakeLists.txt` already puts
  `hal_stub/include` before ESP-IDF's include directories for `linux`
  (`target_include_directories(... BEFORE PRIVATE ...)`, used for the
  mirrored `esp_sleep.h`).
- Layer rule (`.opencode/skills/platform_layers/SKILL.md`): `hal_stub` is
  layer 1 and must not include `libespidfcpp` (layer 2) or `hwconfig` (which
  requires `hal_stub` on `linux`). `libsimulator` (layer 4, via
  `libsimulatortestcases`) may require both `hal_stub` and `libespidfcpp`.
- `espidfcpp::kMaxDs18b20Devices` equals
  `hardware_config::onewire_max_sensors`, which is 3.
  `utility::CentiCelsius` is `utility::Temperature<-2>`: `CentiCelsius{2350}`
  is 23.50 degrees Celsius.
- `Ds18b20Protocol` in
  `components/espidfcpp/libespidfcpp/include/espidfcpp/detail/`
  `ds18b20_protocol.hpp` performs the Dallas search and expects:
  family `0x28` and a valid Dallas CRC-8 (reflected `0x8C`) in byte 7;
  `SearchRom` (`0xF0`), `MatchRom` (`0x55`), `SkipRom` (`0xCC`),
  `ConvertT` (`0x44`), and `ReadScratchpad` (`0xBE`); a 9-byte scratchpad
  whose CRC is checked; and a 12-bit temperature decoded as
  `raw * 100 / 16` centi-degrees, truncated toward zero.
- The driver's GPIO bit slots are timed through `esp_rom_delay_us()`:
  reset drives low 480 us then waits 70 us and samples presence; a write-0
  drives low 60 us, a write-1 6 us; a read drives low 6 us, releases, waits
  9 us and samples, then waits 55 us. On `linux`, ESP-IDF implements
  `esp_rom_delay_us()` with `nanosleep()`, so elapsed wall time cannot
  distinguish 6 us from 60 us reliably.
- `Application::update_sensor_configuration()` runs once in
  `Application::initialize_state()`, so the application sees sensors added in
  the console after its next boot (a console power cycle).
- `mcgowan` and `liblogic` are out of scope and must not change. Component
  and script docs are out of scope too: keep documentation to header and
  in-code comments.

## Design

### Operator numbers and device IDs

- The operator types a hex device number of one or two digits
  (`[0-9A-Fa-f]{1,2}`, no `0x` prefix). It is canonicalized by parsing to a
  byte and formatting as two uppercase hex digits: `3` becomes `03`, `23`
  stays `23`, and `a` becomes `0A`.
- `3` and `03` are the same sensor; duplicates compare the canonical form.
  The empty string, three or more digits, and non-hex characters are errors.
- The canonical two-digit number is the serial byte at index 6 of an 8-byte
  ROM ID in on-wire order:
  - byte 0 is the DS18B20 family byte `0x28`;
  - bytes 1 to 5 are `0x00`;
  - byte 6 is the canonical number byte;
  - byte 7 is the Dallas/Maxim CRC-8 (reflected `0x8C`) over bytes 0 to 6,
    the same value `detail::crc8()` computes in `ds18b20_protocol.hpp`.
- A ROM ID is unique per number, deterministic across runs, and valid for the
  driver's discovery check. Its display text is uppercase, colon-separated
  8-byte hex: `28:00:00:00:00:00:23:CC` for number `23` with CRC byte `CC`.
- The Board pane shows the full device ID with the two-character number field
  (`23`, or `03` for `3`) rendered bold. The padding is deterministic, so the
  same typed number always produces the same ROM and the same highlight.
- The bus capacity stays 3 sensors; any numbers are allowed up to that
  capacity.

### `hal_stub` sensor API and ROM helper

New header `components/hal/hal_stub/include/hal_stub/ds18b20_stub.hpp` and
source `components/hal/hal_stub/ds18b20_stub.cpp`, added to the component's
`SRCS` and `target_sources()`. The API lives in
`namespace thermo::hal::stub` and is `noexcept`:

- `inline constexpr std::size_t kDs18b20StubCapacity = 3;` with a comment
  that it mirrors `hardware_config::onewire_max_sensors` (which cannot be
  included at this layer).
- `struct Ds18b20StubSensor` fields:
  - `std::uint8_t number{};` the canonical byte, echoed as two hex digits;
  - `std::optional<std::int16_t> temperature_centi{};` where an empty optional
    means the device is present but unreadable;
- `std::array<std::uint8_t, 8> ds18b20_stub_device_id(` +
  `std::uint8_t number) noexcept;` returns the 8-byte ROM described above,
  including the CRC.
- `void ds18b20_stub_reset() noexcept;` clears the bus; a fresh process starts
  empty.
- `bool ds18b20_stub_add(std::uint8_t number) noexcept;` appends in insertion
  order; returns false when the bus is full or the number is already
  present.
- `bool ds18b20_stub_remove(std::uint8_t number) noexcept;` returns false
  when absent.
- `bool ds18b20_stub_set(std::uint8_t number,`
  `std::optional<std::int16_t> temperature_centi) noexcept;` replaces the
  temperature; `std::nullopt` marks it present but unreadable; returns false
  when the number is absent.
- `std::size_t ds18b20_stub_count() noexcept;`
- `Ds18b20StubSensor const* ds18b20_stub_sensor(std::size_t index) noexcept;`
  returns nullptr when `index >= count`.

The implementation uses a fixed array in an anonymous namespace, no heap,
no iostreams, and no exceptions.

### Virtual 1-Wire bus in `hal_stub`

- Extend the GPIO model in `components/hal/hal_stub/gpio_stub.cpp` (or a new
  `onewire_stub.cpp` added to `SRCS`) with a pin-level 1-Wire bus driven by
  virtual time. `PinState` records whether the pin was configured with
  `GPIO_MODE_INPUT_OUTPUT_OD` and a pull-up; a pin configured that way is
  the wire bus and its `gpio_set_level()` / `gpio_get_level()` calls feed the
  bus model. Other pins keep their current level and ISR behavior, and
  `gpio_reset_pin()` clears the pin back to the default state (level 0), so
  the existing GPIO and DS18B20 public cases still pass.
- `hal_stub_esp_rom_delay_us(std::uint32_t us)` advances the bus's virtual
  clock by `us` and processes wire transitions, without sleeping.
- Device behavior on the wire, with up to `kDs18b20StubCapacity` stub
  sensors:
  - reset: a low pulse long enough (480 us from the driver) makes the bus
    answer with a presence pulse, so the driver's reset returns true when at
    least one sensor is attached and false when the stub bus is empty;
  - `SearchRom`: run the standard Dallas/Maxim search over all attached
    sensor ROMs so the unchanged driver enumerates each sensor exactly once
    (search order is the driver's Dallas order, not insertion order), with
    family `0x28` and a valid CRC;
  - `MatchRom`: select the device whose 8 ROM bytes match; `SkipRom`
    addresses every device;
  - `ConvertT`: latch each attached device's current `temperature_centi`
    into its scratchpad as the raw two's-complement value
    `round(temperature_centi * 16 / 100)`, so the unchanged driver decodes
    the nearest 12-bit value (`centi * 16 / 100` rounded, then the driver's
    `raw * 100 / 16` truncation); a device with an empty
    `temperature_centi` latches an unreadable scratchpad;
  - `ReadScratchpad`: return the 9-byte scratchpad with the 12-bit config
    byte, the latched temperature in bytes 0 and 1, and a valid CRC in byte
    8; for an empty `temperature_centi`, return a scratchpad whose CRC is
    deliberately wrong so the driver reports an empty `temperature_`
    optional;
  - writes of one and zero bits are distinguished by virtual low duration
    (6 us versus 60 us); reads sample the bit the devices drive during the
    slot.
- Delay shim: add `components/hal/hal_stub/include/esp_rom_sys.h` as a
  top-level header beside the existing mirrored `esp_sleep.h`. It includes
  the real header with `#include_next <esp_rom_sys.h>` and redirects
  `esp_rom_delay_us` to `hal_stub_esp_rom_delay_us`. The existing
  `BEFORE PRIVATE` include of `hal_stub/include` on `linux` gives it to
  `libespidfcpp`'s `ds18b20.cpp` with no `espidfcpp` edit; on the chip the
  real header and real delay are used. Add the header to `target_sources()`
  and a short comment explaining why the mirror exists.
- `libsimulator` gets `hal_stub` in its `PRIV_REQUIRES` so the console can
  drive the stub API directly.

### Console protocol

- Input field `"sensors"` is an array of objects, each with exactly the keys
  `"number"` (a one- or two-digit hex string) and `"temperature"` (a JSON
  number or `null`):
  - an absent `"sensors"` field leaves the bus unchanged, like the power and
    switch fields;
  - a present `"sensors"` field replaces the whole bus; `[]` clears it;
  - `"temperature": null` means the device is present but unreadable
    (`temperature_centi` is empty);
  - extra keys in an entry, including `"device_id"`, are rejected.
- Temperatures are plain decimal degrees Celsius: optional `-`, one or more
  digits, optional `.` followed by one or two digits; no exponent, no leading
  `+`. Convert to centi-degrees as an integer (`21` -> 2100, `21.5` -> 2150,
  `-5.25` -> -525); a third fraction digit is an error rather than rounded.
  Accept values from -32768 to 32767 centi (-327.68 to 327.67 degrees).
- Validate the whole field before touching the stub. Reject with a new
  `ParseError::kInvalidSensors` and the existing error-with-state document
  when:
  - `"sensors"` is not an array or an entry is not an object;
  - an entry is missing `"number"` or `"temperature"` or has another key;
  - a number is not a string or is not one or two hex digits;
  - two entries normalize to the same number;
  - there are more than `kDs18b20StubCapacity` entries;
  - a temperature is neither `null` nor a valid decimal in range.
- The error text is `sensors must be a list of {"number", "temperature"}`
  unless a more specific message is already natural in the parser. Rejected
  input never mutates the stub bus.
- The snapshot gains `"sensors":[...]` after `"led_green"`, always present
  (an empty array when the bus is empty), in bus insertion order. Each entry
  is `{"number":"<NN>","device_id":"<ROM>","temperature":<number>|null}` with
  `device_id` from `ds18b20_stub_device_id` rendered as
  `28:00:00:00:00:00:NN:CC`, and a temperature rendered with exactly two
  decimals (`21.50`, `-5.25`, `0.00`). The derived `device_id` is read-only
  and not accepted on input.
- Code placement:
  - `components/simulator/libsimulator/src/console_protocol_detail.hpp`:
    parsed sensor entries and an optional sensor list field beside
    `SwitchFields`, using a `utility::static_vector` sized to
    `kDs18b20StubCapacity`, checking `full()` before appending so a fourth
    entry is an error rather than silent truncation.
  - `console_parse.cpp`: extend the small scanner; keep the no-JSON-library
    rule (exceptions are off, and the analyzer budget is why the scanner
    exists).
  - `console_apply.cpp`: on a present sensor field, call
    `ds18b20_stub_reset()`, then `ds18b20_stub_add(number)` and
    `ds18b20_stub_set(number, temperature)` for each entry, passing
    `std::nullopt` for a JSON `null`.
  - `console_render.cpp`: render the stub's sensors with their numbers,
    derived device IDs, and temperatures.
  - `components/simulator/libsimulator/CMakeLists.txt`: add `hal_stub` to
    `PRIV_REQUIRES` and note in the header comment that the simulator drives
    the DS18B20 stub.

### `scripts/donny.py` commands, completion, and Board pane

- Grammar, with `NUMBER` one or two hex digits and `VALUE` a decimal Celsius
  value or the word `unknown`:
  - `sensor add NUMBER`
  - `sensor remove NUMBER`
  - `sensor set NUMBER to VALUE`
- Canonicalize numbers the same way as the protocol: parse hex, format as
  two uppercase digits for matching and sending.
- Staged, like `power` and `switch`:
  - commands edit `pending["sensors"]`, a list of
    `{"number": "<NN>", "temperature": <number>|null}` objects;
  - nothing reaches the board until `send`, which transmits the pending
    document and clears it.
- Seeding:
  - the first sensor command of a batch copies the last `MODEL` snapshot's
    `"sensors"` entries into `pending["sensors"]`, keeping only `number` and
    `temperature` (stripping the derived `device_id`);
  - if no model has arrived yet, it seeds an empty list;
  - later edits apply to that staged copy, so `send` transmits the complete
    intended bus and cannot drop a sensor the operator did not touch.
- Validation (failures set `last_message` and leave `pending` unchanged):
  - `add` rejects an invalid number, a number already staged, or a fourth
    sensor;
  - `remove` and `set` reject a number not in the staged set;
  - `set` rejects a malformed number and a value outside the protocol's
    centi-degree range; `unknown` stages `null`.
- `no sensors` removes `pending["sensors"]`, so a following `send` leaves the
  bus unchanged, matching `no power` and `no switch`.
- Board pane: the model snapshot carries `"sensors"`; the pane renders the
  model JSON as before, except the two-character `number` field inside each
  displayed `device_id` value (e.g. `23` in
  `"device_id": "28:00:00:00:00:00:23:CC"`) is drawn with curses `A_BOLD`.
  No other text, pane, or JSON is bold. Extend `_draw_pane` to accept styled
  line segments (or add a sibling styled-line drawing helper) so partial-line
  attributes are possible; the plain text output of `render_model()` stays
  unchanged.
- Restart preservation: `_preserved_state()` copies `"sensors"` from the last
  model alongside `power`, `switch_config`, and `switch_run`, keeping only
  `number` and `temperature` (so the re-sent input contains no derived
  `device_id`), so an auto-restart (crash, or a power off/on reboot)
  re-applies the same numbers and temperatures.
- Completion and help:
  - `sensor` in the top-level completions;
  - `add`, `remove`, `set` for the second word;
  - known numbers for `remove` and `set`;
  - `to` after `sensor set NUMBER`;
  - `unknown` after `to` (and no numeric suggestions);
  - the `help` message lists `sensor`.

## Buckets

Implement and review one bucket at a time following
[`plan_execution`](../../.opencode/skills/plan_execution/SKILL.md). Run
`./scripts/dev.py format` before the checks when C++ changed.

- [x] **Bucket 1 — `hal_stub` sensor model, virtual 1-Wire bus, Linux delay
  shim.**
  - Add `ds18b20_stub.hpp` and `ds18b20_stub.cpp`; add the source to the
    `hal_stub` `SRCS`, and the header to its `target_sources()` list.
  - Implement the fixed-capacity sensor list, canonical ROM derivation
    (family, zero serial bytes, number byte, CRC), and the
    reset/add/remove/set/count/sensor functions.
  - Extend the GPIO model with the virtual-time 1-Wire bus for
    `GPIO_MODE_INPUT_OUTPUT_OD` plus pull-up pins, implementing reset
    presence, Dallas search, Match/Skip ROM, Convert T, and Read Scratchpad
    with the CRC and temperature-encoding rules above.
  - Add `include/esp_rom_sys.h` with `#include_next` and the
    `esp_rom_delay_us` redirect; implement `hal_stub_esp_rom_delay_us` to
    advance virtual time without sleeping. Do not edit any file under
    `components/espidfcpp/`.
  - Add `test_ds18b20_stub.cpp` to `components/hal/tests/test-hal-stub/main/`
    (and its `CMakeLists.txt`) covering reset starts empty, insertion order,
    duplicate/full/absent returns, set and unknown flags, and the ROM shape:
    family `0x28`, zero serial bytes 1 to 5, byte 6 equal to the number, and
    a valid CRC over bytes 0 to 6.
  - Add `test_ds18b20_bus.cpp` to
    `components/simulator/tests/libsimulatortestcases/` (and its
    `CMakeLists.txt`) as the unchanged-wrapper integration test: reset the
    stub, add two sensors (one numeric, one unknown), construct a
    `logic::Board`, call `board.sensors().init()` and `read()`, and check
    that both ROM IDs are discovered in Dallas order with one numeric
    temperature (quantized as the driver decodes it) and one empty optional;
    also check an empty stub bus discovers nothing.
  - Done when `./scripts/dev.py format-check`, `build`, `build --analyzer`,
    and `test-linux` pass with the new cases in the host run, and
    `git diff --name-only` shows no changes under `components/espidfcpp/`,
    `components/logic/`, or `mcgowan/`.

- [x] **Bucket 2 — Simulator console protocol and snapshot.**
  - Extend `console_protocol_detail.hpp`, `console_parse.cpp`,
    `console_apply.cpp`, and `console_render.cpp` with the `"sensors"` input
    and snapshot as specified, including the read-only `"device_id"`.
  - Add `hal_stub` to `libsimulator`'s `PRIV_REQUIRES` and update its
    CMakeLists comment.
  - Update the snapshot literals in
    `components/simulator/tests/libsimulatortestcases/test_console_protocol.cpp`
    for the trailing `"sensors":[]`, and add cases for:
    - a default snapshot ends with `"sensors":[]`;
    - sending two sensors replaces the bus and round-trips unchanged,
      including the derived `device_id`; a one-digit number renders padded
      (`"3"` -> `"03"`), and lowercase input is uppercased;
    - `null` temperature renders as `null`, and two-decimal rendering
      (`21.5` -> `21.50`);
    - a second send replaces the set, and `[]` clears it;
    - each rejection (not an array, missing/extra key, bad hex number,
      duplicate normalized number, fourth entry, bad number, exponent,
      out-of-range value, three fraction digits) returns the error document
      and leaves the stubbed bus unchanged.
  - Done when `./scripts/dev.py format-check`, `build`, `build --analyzer`,
    and `test-linux` pass with the new cases in the simulator suite and the
    existing `test_console_task.cpp` cases still green.

- [x] **Bucket 3 — `scripts/donny.py` commands, completion, and Board pane.**
  - Extend `build_parser()` with the `sensor` subcommands and the
    `no sensors` option, with help strings.
  - Implement hex-number canonicalization, staged seeding, and validation in
    `DonnyConsole.handle_command`, using module-level number and temperature
    validators that mirror the protocol rules (document that they must stay
    in sync).
  - Extend `completion_options()` and the `help` message.
  - Add `"sensors"` (number and temperature only) to `_preserved_state()`.
  - Implement styled Board-pane rendering so the two-character number field
    inside each `device_id` value is bold; keep `render_model()` plain.
  - Extend `scripts/test_donny.py` (`CommandParserTests`,
    `ConsoleCommandTests`, `CompleterTests`, `ModelParsingTests`, and the
    send/preservation and TUI coverage) for:
    - every command stages the expected list, including padding (`3` ->
      `"03"`), case normalization, seeding from the last model (without
      `device_id`), and seeding empty without one;
    - `set` with a decimal and with `unknown`, and `no sensors`;
    - duplicate add, removing or setting an unknown number, a fourth sensor,
      invalid numbers, and out-of-range or malformed temperatures all report
      an error and leave `pending` unchanged;
    - `send` transmits the staged `sensors` list with no `device_id`;
    - completions for `sensor`, `add|remove|set`, known numbers, `to`, and
      `unknown`;
    - a restart preserves `"sensors"` alongside the power and switch fields
      without the derived `device_id`;
    - rendered models place `sensors` after `leds`;
    - the Board-pane lines carry `A_BOLD` on the operator number field of the
      `device_id` and nowhere else.
  - Done when `./scripts/dev.py pycodestyle`, `self-check`, and
    `test-linux` pass.

- [ ] **Bucket 4 — Full gate pass.**
  - Run the complete gate list from the `quality_checks` skill in order:
    `pycodestyle`, `format-check`, `build`, `build --analyzer`,
    `clang-tidy`, `test-linux`, and `self-check`.
  - Confirm no file under `mcgowan/`, `components/logic/`, or
    `components/espidfcpp/` changed, and that `doc/` and `AGENTS.md` files
    were not edited.
  - Done when every gate reports success and the working tree contains only
    the intended `hal_stub`, `libsimulator`, its test, and
    `scripts/donny.py`/`scripts/test_donny.py` changes.

## Deviations

- **Bucket 1 — `std::optional` replaces the `bool` presence.** The original
  plan's `Ds18b20StubSensor` used `bool has_temperature` and
  `ds18b20_stub_set()` took a `bool`. The repository's C++ standards forbid
  storing or passing a `bool`, and a separate enum duplicates state the
  temperature field can carry itself. The stub uses
  `std::optional<std::int16_t> temperature_centi` (empty means present but
  unreadable), and the setter takes the optional directly.
- **Bucket 1 — Virtual bus in `onewire_bus.cpp`.** The bus model lives in a
  new `onewire_bus.cpp` with a private `onewire_bus.hpp` bridge to
  `gpio_stub.cpp`, rather than directly in `gpio_stub.cpp` or in a file named
  `onewire_stub.cpp`. It keeps the GPIO pin model and the 1-Wire state machine
  in separate translation units.
- **Bucket 2 — `kConsoleDocumentCapacity` raised to 512.** A snapshot with
  three sensors now carries each sensor's `number`, colon-separated ROM
  `device_id`, and temperature, and an error-with-state document adds the
  error text in front of it. The old 256-character `ConsoleDocument` was sized
  for error documents without sensors and would overflow; 512 leaves room for
  the full three-sensor form.
- **Bucket 2 — Sensor round-trip test.** The plan's Bucket 2 bullet said
  sending two sensors round-trips unchanged including `device_id`, but the
  same plan rejects `device_id` on input (it is derived state, and `donny.py`
  strips it before sending). The test instead re-sends the same input and
  checks that the resulting snapshot is unchanged, and separately asserts the
  derived `device_id` appears in the rendered document.
- **Bucket 3 — `render_model` LED ordering.** The plan assumed
  `render_model()` already placed `sensors` after the LEDs, but its preferred
  key list named `"leds"` while the protocol emits separate `led_red` and
  `led_green` keys, so `sensors` sorted before the LED keys. Added
  `led_red`/`led_green` to the preferred list so sensors really render last;
  the Board-pane bolding works on the rendered `device_id` lines.
