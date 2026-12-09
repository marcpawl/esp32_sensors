# DS18B20 driver, Wokwi sensors, and HAL removal

## Goal

Continue dismantling the higher-level HAL by creating a canonical,
host-tested DS18B20 driver in `libespidfcpp` and deleting mcgowan's legacy
sensor stack. Add a two-sensor Wokwi wiring diagram for the follow-up work,
which will integrate the new driver with the live `logic::Application` and
`SensorsSample` path.

## Core decision

Reserve `OneWire` for a possible future generic, multi-sensor bus. The
current public API is DS18B20-specific: `Ds18b20`, `ds18b20.hpp`, and a
DS18B20-specific protocol, with deterministic GPIO-line and delay
abstractions.

The driver contract is:

- correct Dallas discovery and ROM/scratchpad CRC validation;
- one bus-wide conversion followed by a blocking 750 ms wait;
- externally powered sensors only, at the default 12-bit resolution;
- at most three DS18B20s, with overflow treated as a contract violation.

## Notes

- The legacy Configure/Run sensor stack is compiled but unreachable:
  `mcgowan/src/main.cpp` has its calls inside `#if 0`. Deleting it causes no
  new runtime regression. The live `logic::Application` already leaves
  `SensorsSample::temperature_sensors_` empty and emits only its chip
  temperature.
- The legacy `/scan` and batch formatter remain compilable with an empty
  sensor list and three null temperature slots. The follow-up integration
  belongs in `components/logic/liblogic/src/application.cpp` and
  `components/logic/liblogic/include/logic/payload.hpp`, not in the legacy
  `run_mode.cpp` path.
- There are no production consumers of the old readings. Removing the HAL
  `OneWire` continues the move of higher-level constructs out of
  `hal_board`; `hal_stub` remains a low-level substitute for ESP-IDF
  functions.
- The old HAL search has two defects: 0-based bit numbers collide with the
  initial `last_discrepancy == 0`, and following a stored ROM `0` below
  `last_discrepancy` fails to update the discrepancy. The replacement uses
  the correct 1-based Dallas algorithm. The old file is then deleted, so no
  separate HAL bug fix is needed.
- The Wokwi bucket adds wiring only. After this plan, no test drives the
  sensors on GPIO 4; protocol behavior is verified by host tests, and the
  public GPIO tests use a separate unconnected test pin.
- `hal::kMaxSensors` remains the shared system capacity used by
  `logic::limits::kSensorCount`. The new `kMaxDs18b20Devices` aliases that
  value rather than introducing a second capacity value. A later integration
  converts the new byte-array IDs and `CentiCelsius` readings into the live
  logic vocabulary; no `std::variant` is added speculatively in this plan.

## Buckets

For each C++ bucket, run `./scripts/dev.py format` on the touched source
directories before the checks. In addition to the bucket's listed build and
test gates, `format-check`, `build --analyzer`, and `clang-tidy` must pass on
those directories before the bucket is committed. Run the normal build
before `clang-tidy` so its compilation databases exist.

- [ ] **Bucket 1 — Wokwi diagram**

  Add two externally powered DS18B20s and their shared pull-up to
  `wokwi/diagram.json`, wired to the real 1-Wire pin:

  - parts `wokwi-ds18b20`, ids `sensor_1` and `sensor_2`, with distinct
    `deviceID` attributes `000000000001` and `000000000002` and explicit
    `familyCode` attributes `28`;
  - for each sensor, connect `VCC` to `esp:3V3.1` with a red wire, `GND`
    to `esp:GND.1` with a black wire, and `DQ` to `esp:4` with a yellow
    wire (the Wokwi power pin is `VCC`, not `VDD`);
  - one part `wokwi-resistor`, id `r_onewire`, value `4700`, between the
    shared DQ net and `esp:3V3.1`, using yellow on the DQ side and red on
    the supply side;
  - place the parts clear of the existing switch, button, and LED wiring,
    keeping the JSON valid.

  Update `wokwi/Wokwi.md`:

  - add a board-model row for the two DS18B20s on GPIO 4 with one shared
    4.7 kOhm pull-up to 3V3;
  - document the red/VCC, black/GND, and yellow/DQ wiring;
  - record both unique device IDs and the `28` family code;
  - state that Wokwi models two sensors while the driver and reference
    board allow three, and that this plan does not yet drive them.

  Done when `python3 -m json.tool wokwi/diagram.json` succeeds and the
  table, part pins, unique IDs, pull-up, and wire colors agree with the
  wiring above. No firmware run is required for this diagram-only bucket.

- [ ] **Bucket 2 — DS18B20 driver, protocol, and CMake**

  Create
  `components/espidfcpp/libespidfcpp/include/espidfcpp/ds18b20.hpp` from
  the sketch
  `components/espidfcpp/libespidfcpp/include/espidfcpp/onewrire.hpp`.
  Replace the sketch's contents rather than preserving its incomplete API.
  The public header declares, in `thermo::espidfcpp`:

  - includes for `<array>`, `<cstddef>`, `<optional>`,
    `espidfcpp/gpio.hpp`, `hal/ds18b20_types.hpp`,
    `utility/static_vector.hpp`, and `utility/temperature.hpp`;
  - `inline constexpr std::size_t kMaxDs18b20Devices = hal::kMaxSensors;`;
  - `using DeviceId = std::array<std::byte, 8>;`, stored in on-wire order
    with the family byte at index 0 and ROM CRC at index 7;
  - `struct TemperatureSensorReading { DeviceId device_id_{};
    std::optional<utility::CentiCelsius> temperature_; };`;
  - `using Ds18b20Readings =
    utility::static_vector<TemperatureSensorReading, kMaxDs18b20Devices>;`;
  - `class Ds18b20` with an `explicit Ds18b20(Gpio gpio) noexcept`
    constructor, deleted copy operations, a destructor, `void init()
    noexcept`, and `Ds18b20Readings read() noexcept`;
  - private `Gpio gpio_` and `bool initialized_ = false` members. A
    user-declared destructor and deleted copies make the class non-movable;
    there is no default constructor, move operation, or `create()` factory.

  Construction does not touch hardware. The caller must call `init()` once
  before `read()`; reading before successful initialization is a contract
  violation. `initialized_` becomes true only after successful GPIO setup.

  Add
  `components/espidfcpp/libespidfcpp/include/espidfcpp/detail/ds18b20_protocol.hpp`:

  - a `LineLike` concept requiring `bool reset() noexcept`,
    `void write_bit(bool) noexcept`, and `bool read_bit() noexcept`;
  - a `DelayLike` concept requiring `void delay_ms(std::uint32_t)
    noexcept`;
  - `template<LineLike Line, DelayLike Delay> class Ds18b20Protocol`,
    constructed from `Line&` and `Delay&`, whose `read() noexcept` returns
    `Ds18b20Readings`;
  - Dallas/Maxim CRC8 with reflected polynomial `0x8C`, applied to both the
    first seven ROM bytes and the first eight scratchpad bytes;
  - discovery across the full Dallas search space, retaining only ROMs with
    family `0x28` and a valid ROM CRC;
  - the Dallas search with 1-based bit numbers, `last_discrepancy`,
    `last_zero`, and the `last_zero` update when a stored ROM `0` is
    followed below `last_discrepancy`;
  - discovery followed, when at least one DS18B20 was found, by one
    `SKIP ROM` + `CONVERT T`, exactly `delay_ms(750)`, and one
    `MATCH ROM` + `READ SCRATCHPAD` sequence per discovered device;
  - conversion from the signed raw scratchpad value to `CentiCelsius` with
    `raw * 100 / 16` in `int` arithmetic before narrowing, including the
    defined truncation toward zero for fractional centidegrees.

  An empty bus returns no readings and performs no conversion or delay. If
  presence disappears before conversion, return the discovered IDs with
  null temperatures and do not delay. A missing presence during a device's
  scratchpad sequence or a bad scratchpad CRC yields `std::nullopt` for
  that device. Discovery of a fourth valid DS18B20 may abort through the
  fixed-capacity result, as the agreed capacity contract permits.

  Add `components/espidfcpp/libespidfcpp/src/ds18b20.cpp`:

  - an anonymous `GpioLine` implementing reset and bit I/O like
    `components/hal/hal_board/onewire.cpp`, using `esp_rom_delay_us()` and
    the `portENTER_CRITICAL` guard only around reset/bit slots;
  - an anonymous `FreeRtosDelay` whose `delay_ms()` calls
    `vTaskDelay(pdMS_TO_TICKS(milliseconds))`, outside all critical
    sections, so conversion does not busy-wait for 750 ms;
  - `Ds18b20::init()` configuring `GPIO_MODE_INPUT_OUTPUT_OD` with the
    internal pull-up enabled and releasing the line high; driver errors
    abort through `ESP_ERROR_CHECK`;
  - `Ds18b20::read()` constructing the line and delay objects and delegating
    to `Ds18b20Protocol<GpioLine, FreeRtosDelay>`;
  - a destructor calling `gpio_reset_pin()` only when initialization
    succeeded.

  Update `components/espidfcpp/libespidfcpp/CMakeLists.txt`:

  - add `src/ds18b20.cpp` to `ESPIDFCPP_SRCS`;
  - add `ds18b20.hpp` and `detail/ds18b20_protocol.hpp` to
    `target_sources()`.

  Delete the misspelled `onewrire.hpp`, which no CMake target references.
  No `OneWire`, `OneWireProtocol`, `onewire.hpp`, or
  `onewire_protocol.hpp` API is introduced in `libespidfcpp`.

  Done when these both compile the new source on their respective targets:

  ```sh
  ./scripts/dev.py build unit-tests/unit-tests-linux
  ./scripts/dev.py build unit-tests/unit-tests-esp32
  ```

- [ ] **Bucket 3 — Protocol and public-driver tests**

  Add
  `components/espidfcpp/tests/libespidfcpptestcases/src/test_ds18b20.cpp`
  to the common `test_srcs` in
  `components/espidfcpp/tests/libespidfcpptestcases/CMakeLists.txt`, so the
  chip-safe cases build for both consolidated targets.

  Add `thermo::pins::test::kDs18b20{8}` to
  `components/hal/hal_common/include/hal/pin_map.hpp`. GPIO 8 is a
  dedicated, output-capable test resource: it is not connected on the
  reference board or in Wokwi and is not shared with the LED, switch, or ISR
  cases. Construct the public wrapper with
  `Gpio{static_cast<gpio_num_t>(thermo::pins::test::kDs18b20.as_int())}`;
  `hal::Gpio` does not implicitly convert to `espidfcpp::Gpio`.

  Include a bit-level fake line and fake delay in the test source:

  - model zero to three devices with unique ROM IDs, family bytes, valid or
    deliberately wrong ROM CRCs, raw scratchpads, and valid or deliberately
    wrong scratchpad CRCs;
  - answer `reset()` with presence when at least one modeled device exists,
    with a test hook that can remove presence after discovery;
  - implement `SEARCH ROM` using the wired-AND of each device bit and the
    wired-AND of its complement;
  - implement `MATCH ROM`, `SKIP ROM`, `CONVERT T`, and `READ SCRATCHPAD`
    by accumulating written bits and shifting read bits;
  - make `CONVERT T` pending until the fake delay records 750 ms, proving
    that the protocol cannot read a fresh scratchpad without waiting;
  - record conversion and delay calls so an empty bus and a lost-presence
    bus can be checked for doing neither.

  Protocol cases:

  - an empty bus returns no readings and never starts conversion;
  - one device returns its exact ROM ID and temperature, with one 750 ms
    delay;
  - two and three devices are all discovered in Dallas search order; choose
    and document ROM fixtures that exercise both the initial 1-based-bit
    case and the stored-ROM-`0` discrepancy path that the old HAL failed;
  - a wrong ROM CRC or non-`0x28` family excludes that device without
    preventing later valid devices from being discovered;
  - a bad scratchpad CRC yields `std::nullopt` for that device only;
  - loss of presence after discovery returns the IDs with null temperatures
    and does not wait;
  - a negative raw value converts correctly, including a fractional
    centidegree case that checks truncation toward zero;
  - exactly `kMaxDs18b20Devices` devices fit. No fourth-device death test is
    needed because `static_vector` overflow is already covered by
    `libutilitytestcases`.

  Compare `Readings` by size and per element. `DeviceId` supports equality,
  but `static_vector` and `CentiCelsius` do not; compare temperatures with
  `reading.temperature_->raw()` against an `int16_t` expected value.

  Public-class cases on GPIO 8:

  - `init()` leaves the released line high on both targets;
  - `read()` with no attached sensor returns an empty result on both
    targets;
  - on Linux only, a scoped driver's destructor restores the stub's reset
    level, observable as low;
  - on the chip, the scoped construction/init/destruction case verifies
    safe teardown without asserting a floating pin's level.

  Guard only the reset-level assertion with
  `#if defined(CONFIG_IDF_TARGET_LINUX)`. Call `gpio_reset_pin()` during
  each public case's cleanup so no GPIO state leaks into another case.

  Done when the host and on-target suites pass:

  ```sh
  ./scripts/dev.py test-linux unit-tests/unit-tests-linux
  ./scripts/dev.py build unit-tests/unit-tests-esp32
  ./scripts/dev.py test-esp32 unit-tests/unit-tests-esp32
  ```

- [ ] **Bucket 4 — Delete mcgowan's legacy sensor stack**

  This bucket edits the legacy compiled-but-unreachable path described in
  the Notes; it does not rewire the live `logic::Application` path.

  Delete these files and their entries in `mcgowan/main/CMakeLists.txt`:

  - `mcgowan/src/onewire_bus.cpp`
  - `mcgowan/src/ds18b20.cpp`
  - `mcgowan/src/sensor_manager.cpp`
  - `mcgowan/src/include/sensor.hpp`

  Rewire the remaining legacy callers so they still compile without sensor
  readings:

  - `mcgowan/src/configure_mode.cpp`: remove the `SensorManager`, its init,
    ROM parsing, discovered-ROM mapping seeding, and related includes.
    Change `make_snapshot()` to take only `PowerManager&`, fill only power
    fields, and update the server lambda capture accordingly;
  - `mcgowan/src/run_mode.cpp`: remove the manager, cached/discovered ROM
    logic, conversion wait, and stale sensor-read comments. Change
    `make_record()` to take only age and battery and write `kTempNull` to
    all three slots. Delete `names_for()`, change `stub_upload()` to take
    only config and RTC state, and pass an empty `SensorNames` to the batch
    formatter;
  - `mcgowan/src/include/https_server.hpp`: remove the `ReadingList sensors`
    member from `ScanSnapshot` and the `sensor.hpp` include;
  - `mcgowan/src/config_page.cpp`: remove sensor-row generation and its ROM
    and temperature includes. `/scan` always emits an empty sensor array,
    and the Device ID mapping table always has zero rows. Keep the existing
    render signatures to avoid unrelated caller churn, leaving newly unused
    parameters unnamed in definitions;
  - `mcgowan/src/https_server.cpp`: retain mapping POST validation and NVS
    persistence. Saving starts from the current config and does not erase
    stored mappings, although the legacy table cannot display them until
    the follow-up integration;
  - `mcgowan/src/include/constants.hpp`: keep the shared pin-map
    re-export, but remove comments that name the deleted sensor consumers.

  Update the legacy config-page tests in
  `components/logic/tests/liblogictestcases/test_config_page.cpp`:

  - remove `sensor.hpp`, ROM helpers, and the `RomId`/`DS18B20Reading`
    aliases;
  - delete the sensor-entry cases for ROM/name/temperature rendering,
    escaping, missing temperatures, and comma separation rather than
    moving them to another reading type;
  - retain the empty-array, power-source, battery, and top-level field-order
    cases against a default `ScanSnapshot`.

  Preserve the RTC binary layout while removing ROM-cache behavior in
  `components/logic/liblogic/include/logic/rtc_state.hpp`:

  - rename `rom_ids` to `reserved_rom_ids` without changing its type,
    position, size, or alignment; spell its element type `hal::RomId`
    directly and remove the `logic::RomId` re-export;
  - document that the reserved field is ignored and exists only to keep
    `wifi` and `last_upload_ok` at their previous RTC offsets;
  - update the header comments so only the live buffer is described as a
    cache;
  - in `components/logic/tests/liblogictestcases/test_rtc_buffer.cpp`,
    delete the ROM-capacity case and all `rom_ids` reset interactions;
  - update `doc/Specification.md` section 8 to name the reserved field and
    explain the layout-compatibility reason, without claiming it is an
    active ROM cache.

  Keep `components/logic/liblogic/include/logic/pin_map.hpp`'s GPIO 4
  `kWireBus` and `hal/pin_map.hpp`'s physical `kWireBus` for the follow-up
  integration. Keep the legacy batch schema: its samples carry three null
  temperature slots and fallback sensor keys. The live payload remains
  unchanged and still contains only the chip temperature.

  Done when the firmware and both consolidated test targets compile, the
  host suite passes, and no legacy sensor symbols remain:

  ```sh
  ./scripts/dev.py build mcgowan unit-tests/unit-tests-esp32
  ./scripts/dev.py test-linux unit-tests/unit-tests-linux
  rg 'OneWireBus|SensorManager|ReadingList|RomIdList|\brom_ids\b' \
    mcgowan components/logic
  ```

  The `rg` command must produce no matches.

- [ ] **Bucket 5 — Remove 1-Wire from the HAL**

  Delete:

  - `components/hal/hal_board/include/hal_board/onewire.hpp`
  - `components/hal/hal_board/onewire.cpp`
  - `components/hal/hal_stub/include/hal_stub/onewire.hpp`
  - `components/hal/hal_stub/onewire_stub.cpp`
  - `components/hal/hal_common/include/hal/onewire_types.hpp`
  - `components/hal/tests/test-hal-stub/main/test_hal_onewire.cpp`

  Update the board vocabulary and implementations:

  - `components/hal/hal_common/include/hal/board_types.hpp`: remove the
    `onewire_types.hpp` include, `BoardPins::one_wire`, both `OneWireLike`
    requirements, and comments describing device ownership/accessors;
  - `components/hal/hal_board/include/hal_board/board.hpp` and
    `components/hal/hal_board/board.cpp`: remove `one_wire_`, its
    accessors and init call, and stale aggregate-device comments;
  - `components/hal/hal_stub/include/hal_stub/board_stub.hpp` and
    `components/hal/hal_stub/board_stub.cpp`: make the equivalent changes;
  - `components/hal/hal_board/CMakeLists.txt` and
    `components/hal/hal_stub/CMakeLists.txt`: remove all deleted sources
    and headers from both source lists and `target_sources()`;
  - `components/hal/hal_common/CMakeLists.txt`: remove
    `include/hal/onewire_types.hpp`, the now-unneeded `libutility`
    requirement, and its `OneWireLike` comment;
  - `components/hal/hal_common/include/hal/gpio.hpp` and the mirrored
    `components/hal/hal_stub/include/hal/gpio.hpp`: remove the stale
    `OneWire::create(gpio)` rationale without changing `Gpio`.

  Keep `hal::pins::kWireBus` and its `test_hal_gpio.cpp` assertions: it is
  physical pin-map vocabulary, not a HAL bus interface.

  Update the tests and their build definitions:

  - `test-hal-common/main/test_hal_board_types.cpp`: remove the stub
    OneWire include/using/member/accessors and the `kWireBus` assertion.
    Keep the remaining `BoardPins` defaults and board-concept cases;
  - `test-hal-common/main/CMakeLists.txt`: remove `hal_stub` from
    `PRIV_REQUIRES` and rewrite its rationale comment;
  - `test-hal-common/CMakeLists.txt`: use `set(COMPONENTS main hal_common)`,
    remove the now-unneeded utility component search path, and update the
    comments that said the concept needed `hal_stub`;
  - `test-hal-stub/main/test_hal_board.cpp`: remove the OneWire include,
    `.one_wire` designated initializer, both accessor cases, the const
    accessor case, and stale comments. Keep construction, idempotent init,
    wake-cause, and `BoardLike` coverage;
  - `test-hal-stub/main/CMakeLists.txt`: remove `test_hal_onewire.cpp`
    from the case sources.

  Keep `components/hal/hal_common/include/hal/ds18b20_types.hpp`, but only
  for vocabulary that still has consumers:

  - retain `RomId` for application configuration and `kMaxSensors` for
    `logic::limits` and the new driver's alias;
  - delete the now-unused `DS18B20Reading` and `<optional>` include;
  - update the header comment so it no longer claims to own the driver's
    reading type or fixed-capacity lists;
  - `RomIdList`, `ReadingList`, and `OneWireLike` disappear with
    `onewire_types.hpp`.

  Update documentation that describes the removed contract:

  - `components/hal/AGENTS.md`: remove the 1-Wire list/concept text and
    revise board/header-pair statements that assumed an owned bus device;
  - `components/utility/AGENTS.md`: rewrite the layer rationale so it no
    longer says the HAL needs `libutility` through `OneWireLike`;
  - `.opencode/skills/platform_layers/SKILL.md`: change `hal_common`'s
    dependency edge to `esp_common` only and `test-hal-common`'s edge to
    `hal_common` only, including the test-allowance rationale;
  - any other `.opencode` skill text naming the removed HAL contract;
  - `.opencode/commands/review.md`: keep useful protocol review checks, but
    update stale references so they apply to the new `Ds18b20` driver
    rather than the deleted HAL classes.

  Done when the full build compiles every edited application and HAL
  project, every host suite passes, and no removed HAL symbols remain:

  ```sh
  ./scripts/dev.py build
  ./scripts/dev.py test-linux
  rg 'OneWireLike|one_wire|hal_board/onewire|hal_stub/onewire|OneWire::create|RomIdList|ReadingList|DS18B20Reading' \
    components/hal
  ```

  The `rg` command must produce no matches. The full repository
  `format-check`, `build --analyzer`, and `clang-tidy` gates must also pass
  before this final bucket is committed.

## Deviations
