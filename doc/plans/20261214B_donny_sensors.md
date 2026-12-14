# Donny simulated temperature sensors

**Goal.** `donny` presents a controllable 1-Wire bus of DS18B20 temperature
sensors, so the unmodified application discovers those sensors and reads the
temperatures the operator sets from the `donny.py` console, with the sensor
set shown in the Board pane.

**Core decision.** The fake sensors live behind a host-only `hal_stub` hook
that `Ds18b20::read()` consults on `linux`; the simulator's console protocol
carries the full staged sensor set (`sensors` field, applied atomically on
`send`), where each sensor is a short label that the stub maps to a stable
synthetic ROM ID, so the application's persisted mappings survive
`donny.elf` restarts.

## Background

- `scripts/donny.py` drives `donny.elf` over a line-based JSON console:
  `MODEL <json>` snapshots on stdout and one JSON document per line on stdin.
  Its curses TUI has Board, Settings, Console, and Commands panes; the Board
  pane renders the most recent model through `render_model()`, which already
  orders a `sensors` key after the LEDs.
- `BoardSimulator` (`components/simulator/libsimulator/include/simulator/`
  `board_simulator.hpp`) derives from `logic::Board`, which owns
  `espidfcpp::Ds18b20 sensors_`. There is no fake sensor data today:
  `Ds18b20::read()` bit-bangs `hal_stub`'s GPIO model, so the bus is always
  empty.
- `hal_stub` already has host-only test controls in
  `components/hal/hal_stub/include/hal_stub/temperature_sensor_stub.hpp` for
  the on-chip temperature sensor. A DS18B20 control header follows that
  pattern.
- Layer rule (`.opencode/skills/platform_layers/SKILL.md`): `hal_stub` is
  layer 1 and must not include `libespidfcpp` (layer 2) or `hwconfig`
  (which requires `hal_stub` on `linux`). `libespidfcpp` and `libsimulator`
  (layer 4) may both require `hal_stub`.
- `espidfcpp::kMaxDs18b20Devices` equals
  `hardware_config::onewire_max_sensors`, which is 3.
  `utility::CentiCelsius` is `utility::Temperature<-2>`: `CentiCelsius{2350}`
  is 23.50 degrees Celsius.
- `Application::update_sensor_configuration()` runs once in
  `Application::initialize_state()`, so the application sees sensors added in
  the console after its next boot (a console power cycle).
- `mcgowan` and `liblogic` are out of scope and must not change. Component
  and script docs are out of scope too: keep documentation to header and
  in-code comments.

## Design

### Short labels and stable ROM IDs

- The operator types a short label, never ROM bytes. A label is 1 to 24
  characters from `[A-Za-z0-9_.-]`.
- The label maps deterministically to an 8-byte ROM ID in on-wire order:
  - byte 0 is the DS18B20 family byte `0x28`;
  - bytes 1 to 6 are the low 48 bits of a 64-bit FNV-1a hash of the label's
    bytes, written big-endian;
  - byte 7 is the Dallas CRC-8 (reflected polynomial `0x31`) over bytes 0 to
    6, the same value `detail::crc8()` computes in
    `espidfcpp/detail/ds18b20_protocol.hpp`. That header is private to
    `libespidfcpp`, so the stub carries its own small CRC helper with a
    comment naming the source.
- The same label always produces the same ROM ID, so the application's NVS
  sensor-name mappings survive a simulator restart.
- The mapping exists once, in `hal_stub`; the protocol and `donny.py` carry
  labels only.

### `hal_stub` contract

New header `components/hal/hal_stub/include/hal_stub/ds18b20_stub.hpp` and
source `components/hal/hal_stub/ds18b20_stub.cpp`, added to `SRCS` in
`components/hal/hal_stub/CMakeLists.txt`. The API lives in
`namespace thermo::hal::stub` and is `noexcept`:

- `inline constexpr std::size_t kDs18b20StubCapacity = 3;` with a comment
  that it mirrors `hardware_config::onewire_max_sensors` (which cannot be
  included here).
- `inline constexpr std::size_t kDs18b20StubMaxLabel = 24;`
- `struct Ds18b20StubSensor` fields:
  - `std::array<std::uint8_t, 8> device_id{};` in on-wire order;
  - `char label[kDs18b20StubMaxLabel + 1]{};` NUL-terminated;
  - `std::int16_t temperature_centi{};`
  - `bool has_temperature{false};`
- `void ds18b20_stub_reset();` clears the bus; a fresh process starts empty.
- `bool ds18b20_stub_add(char const* label);` appends in insertion order;
  returns false when the bus is full, the label is already present, or the
  label is null or violates the label rule.
- `bool ds18b20_stub_remove(char const* label);` returns false when absent.
- `bool ds18b20_stub_set(char const* label, std::int16_t centi,`
  `bool has_temperature);` replaces the temperature and presence flag;
  returns false when the label is absent.
- `std::size_t ds18b20_stub_count();`
- `Ds18b20StubSensor const* ds18b20_stub_sensor(std::size_t index);`
  returns nullptr when `index >= count`.

The implementation uses a fixed array in an anonymous namespace, no heap,
no iostreams, and no exceptions.

### Linux `Ds18b20::read()`

In `components/espidfcpp/libespidfcpp/src/ds18b20.cpp`:

- Guard the bit-bang helpers (`GpioLine`, `FreeRtosDelay`) and the existing
  `Ds18b20::read()` body with `#if !defined(CONFIG_IDF_TARGET_LINUX)`, the
  same target switch `src/wifi.cpp` uses, so no unused helper warns on the
  host.
- On `linux`, `Ds18b20::read()` asserts `initialized_` exactly as before and
  returns one `TemperatureSensorReading` per stub sensor in insertion order:
  copy `device_id` byte-for-byte into `device_id_`, and set `temperature_` to
  `utility::CentiCelsius{sensor.temperature_centi}` only when
  `has_temperature` is true.
- `init()` and the destructor stay unchanged. `init()` still configures the
  stub GPIO line; on the host that is a harmless stub call.
- The existing `espidfcpp Ds18b20: read with no sensor is empty` case keeps
  passing because the stub starts empty.

### Console protocol

- Input field `"sensors"` is an array of objects, each with both keys
  `"label"` (a string) and `"temperature"` (a JSON number or `null`):
  - an absent `"sensors"` field leaves the bus unchanged, like the power and
    switch fields;
  - a present `"sensors"` field replaces the whole bus; `[]` clears it;
  - `"temperature": null` means the device is present but unreadable
    (`has_temperature = false`).
- Temperatures are plain decimal degrees Celsius: optional `-`, one or more
  digits, optional `.` followed by one or two digits; no exponent, no leading
  `+`. Convert to centi-degrees as an integer (`21` -> 2100, `21.5` -> 2150,
  `-5.25` -> -525); a third fraction digit is an error rather than rounded.
  Accept values from -32768 to 32767 centi (-327.68 to 327.67 degrees).
- Validate the whole field before touching the stub. Reject with a new
  `ParseError::kInvalidSensors` and the existing error-with-state document
  when:
  - `"sensors"` is not an array or an entry is not an object;
  - an entry is missing `"label"` or `"temperature"`;
  - a label is not a string or violates the label rule;
  - a label repeats within the array;
  - there are more than `kDs18b20StubCapacity` entries;
  - a temperature is neither `null` nor a valid decimal in range.
- The error text is `sensors must be a list of {"label", "temperature"}`
  unless a more specific message is already natural in the parser. Rejected
  input never mutates the bus.
- The snapshot gains `"sensors":[...]` after `"led_green"`, always present
  (an empty array when the bus is empty), in bus insertion order. Each entry
  is `{"label":"<label>","temperature":<number>|null}`. A temperature
  renders with exactly two decimals (`21.50`, `-5.25`, `0.00`), which is
  valid JSON and round-trips through the parser.
- Code placement:
  - `components/simulator/libsimulator/src/console_protocol_detail.hpp`:
    a parsed sensor struct and an optional sensor list field beside
    `SwitchFields`. Use `utility::static_vector` sized to
    `kDs18b20StubCapacity`, checking `full()` before appending so a fourth
    entry is an error rather than silent truncation.
  - `console_parse.cpp`: extend the small scanner; keep the no-JSON-library
    rule (exceptions are off, and the analyzer budget is why the scanner
    exists).
  - `console_apply.cpp`: on a present sensor field, call
    `ds18b20_stub_reset()`, then `ds18b20_stub_add(label)` and
    `ds18b20_stub_set(label, centi, has_temperature)` for each entry.
  - `console_render.cpp`: render the stub's sensors.
  - `components/simulator/libsimulator/CMakeLists.txt`: add `hal_stub` to
    `PRIV_REQUIRES` and note in the header comment that the simulator drives
    the DS18B20 stub.

### `scripts/donny.py` commands

- Grammar:
  - `sensor add LABEL`
  - `sensor remove LABEL`
  - `sensor set LABEL to VALUE`
- `VALUE` is a decimal Celsius value (same grammar and range as the
  protocol) or the word `unknown`.
- Staged, like `power` and `switch`:
  - commands edit `pending["sensors"]`, a list of
    `{"label": ..., "temperature": ...}` objects;
  - nothing reaches the board until `send`, which transmits the pending
    document and clears it.
- Seeding:
  - the first sensor command of a batch copies the last `MODEL` snapshot's
    `"sensors"` list into `pending["sensors"]`;
  - if no model has arrived yet, it seeds an empty list;
  - later edits apply to that staged copy, so `send` transmits the complete
    intended bus and cannot drop a sensor the operator did not touch.
- Validation (failures set `last_message` and leave `pending` unchanged):
  - `add` rejects an invalid label, a label already staged, or a fourth
    sensor;
  - `remove` and `set` reject a label not in the staged set;
  - `set` rejects a malformed number and a value outside the protocol's
    centi-degree range; `unknown` stages `null`.
- `no sensors` removes `pending["sensors"]`, so a following `send` leaves the
  bus unchanged, matching `no power` and `no switch`.
- Board pane: the model snapshot now carries `"sensors"`; `render_model()`
  already places it after the LEDs, so the pane shows labels and readings as
  JSON with no extra decoration.
- Restart preservation: `_preserved_state()` copies `"sensors"` from the last
  model alongside `power`, `switch_config`, and `switch_run`, so an
  auto-restart (crash, or a power off/on reboot) re-applies the same labels
  and temperatures.
- Completion and help:
  - `sensor` in the top-level completions;
  - `add`, `remove`, `set` for the second word;
  - staged labels for `remove` and `set`;
  - `to` after `sensor set LABEL`;
  - `unknown` after `to` (and no numeric suggestions);
  - the `help` message lists `sensor`.

## Buckets

Implement and review one bucket at a time following
[`plan_execution`](../../.opencode/skills/plan_execution/SKILL.md). Run
`./scripts/dev.py format` before the checks when C++ changed.

- [ ] **Bucket 1 — `hal_stub` DS18B20 model and the Linux read path.**
  - Add `ds18b20_stub.hpp` and `ds18b20_stub.cpp`; add the source to the
    `hal_stub` `SRCS`.
  - Implement the label rule, the FNV-1a plus CRC-8 ROM ID derivation, the
    three-slot bus, and the reset/add/remove/set/count/sensor functions with
    the contract above.
  - Switch `Ds18b20::read()` on `linux` to the stub as described; leave the
    chip path byte-for-byte unchanged.
  - Add `test_ds18b20_stub.cpp` to `components/hal/tests/test-hal-stub/main/`
    (and its `CMakeLists.txt`) covering: reset starts empty; add keeps
    insertion order; the derived ID has family `0x28` and a valid CRC-8 over
    bytes 0 to 6; the same label derives the same ID after reset and a
    different label a different ID; adding a duplicate, a fourth sensor, an
    empty label, a 25-character label, and a label with a space each return
    false; remove and set on an unknown label return false; set stores a
    temperature and clears it with `has_temperature = false`.
  - Add a `CONFIG_IDF_TARGET_LINUX` case to
    `components/espidfcpp/tests/libespidfcpptestcases/src/test_ds18b20.cpp`
    that resets the stub, adds two sensors (one numeric, one unknown),
    calls `init()` and `read()`, and checks the IDs, order, temperatures, and
    the empty optional.
  - Done when `./scripts/dev.py format-check`, `build` (chip and linux),
    `build --analyzer`, and `test-linux` pass and the new cases appear in
    the host run.

- [ ] **Bucket 2 — Simulator console protocol and snapshot.**
  - Extend `console_protocol_detail.hpp`, `console_parse.cpp`,
    `console_apply.cpp`, and `console_render.cpp` with the `"sensors"`
    field and snapshot as specified.
  - Add `hal_stub` to `libsimulator`'s `PRIV_REQUIRES` and update the
    CMakeLists comment.
  - Update the snapshot literals in
    `components/simulator/tests/libsimulatortestcases/test_console_protocol.cpp`
    for the trailing `"sensors":[]`, and add cases for:
    - a default snapshot ends with `"sensors":[]`;
    - sending two sensors replaces the bus and round-trips unchanged;
    - `null` temperature renders as `null`, and two-decimal rendering
      (`21.5` -> `21.50`);
    - a second send replaces the set, and `[]` clears it;
    - each rejection (not an array, missing key, bad label, duplicate label,
      fourth entry, bad number, exponent, out-of-range value, three fraction
      digits) returns the error document and leaves the stubbed bus
      unchanged.
  - Done when `./scripts/dev.py format-check`, `build`, `build --analyzer`,
    and `test-linux` pass with the new cases in the simulator suite and the
    existing `test_console_task.cpp` cases still green.

- [ ] **Bucket 3 — `scripts/donny.py` commands, completion, and Board pane.**
  - Extend `build_parser()` with the `sensor` subcommands and the `no
    sensors` option, with help strings.
  - Implement staged seeding and validation in `DonnyConsole.handle_command`
    using module-level label and temperature validators that mirror the
    protocol rules (document that they must stay in sync).
  - Extend `completion_options()` and the `help` message.
  - Add `"sensors"` to `_preserved_state()`.
  - Extend `scripts/test_donny.py` (`CommandParserTests`,
    `ConsoleCommandTests`, `CompleterTests`, `ModelParsingTests`, and the
    send/preservation coverage) for:
    - every command stages the expected list, including seeding from the
      last model and seeding empty without one;
    - `set` with a decimal and with `unknown`, and `no sensors`;
    - duplicate add, removing or setting an unknown label, a fourth sensor,
      invalid labels, and out-of-range or malformed temperatures all report
      an error and leave `pending` unchanged;
    - `send` transmits the staged `sensors` list;
    - completions for `sensor`, `add|remove|set`, staged labels, `to`, and
      `unknown`;
    - a restart preserves `"sensors"` alongside the power and switch fields;
    - rendered models place `sensors` after `leds`.
  - Done when `./scripts/dev.py pycodestyle`, `self-check`, and
    `test-linux` pass.

- [ ] **Bucket 4 — Full gate pass.**
  - Run the complete gate list from the `quality_checks` skill in order:
    `pycodestyle`, `format-check`, `build`, `build --analyzer`,
    `clang-tidy`, `test-linux`, and `self-check`.
  - Confirm no file under `mcgowan/` or `components/logic/` changed outside
    the plan, and that `doc/` and `AGENTS.md` files were not edited.
  - Done when every gate reports success and the working tree contains only
    the intended `hal_stub`, `libespidfcpp`, `libsimulator`, test, and
    `scripts/donny.py`/`scripts/test_donny.py` changes.

## Deviations
