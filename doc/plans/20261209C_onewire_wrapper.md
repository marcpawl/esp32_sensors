# OneWire wrapper, Wokwi sensor, and HAL removal

## Goal

Make `libespidfcpp`'s `OneWire` the canonical, host-tested DS18B20 driver:
a bit-banged GPIO bus that returns up to three device IDs with optional
`CentiCelsius` readings, model one DS18B20 and its pull-up in Wokwi, and
delete the obsolete 1-Wire code from `mcgowan` and the HAL.

## Core decision

`libespidfcpp` owns the driver, bit-banged on GPIO, with the protocol
separated from the GPIO line so host tests drive a deterministic DS18B20
model. The multi-device search bug in the old HAL loop is fixed by porting
the Dallas search correctly, and every old copy of the driver is removed.

## Notes

- `mcgowan`'s sensor stack is deleted and Configure/Run mode stop reading
  DS18B20s. `/scan` reports an empty sensor list and uploaded samples carry
  null temperatures until a later task rewires the firmware to
  `espidfcpp::OneWire`. This is an accepted specification regression.
- The HAL `OneWire` is not used by the firmware today, so removing it only
  touches HAL sources, HAL tests, and docs.
- The corrected search replaces the buggy algorithm in
  `hal_board/onewire.cpp`; that file is deleted, so no separate bug fix is
  needed.

## Buckets

- [ ] **Bucket 1 — Wokwi diagram**

  Add one DS18B20 and its pull-up to `wokwi/diagram.json`, wired to the
  real 1-Wire pin:

  - part `wokwi-ds18b20`, id `sensor_1`, with `VDD` to `esp:3V3.1`,
    `GND` to `esp:GND.1`, and `DQ` to `esp:4`;
  - part `wokwi-resistor`, id `r_onewire`, value `4700`, between
    `sensor_1:DQ` and `esp:3V3.1`;
  - place the parts clear of the existing switch, button, and LED wiring,
    keeping the JSON valid.

  Update `wokwi/Wokwi.md`:

  - add a board-model row for the DS18B20 on GPIO 4 with the 4.7 kOhm
    pull-up to 3V3;
  - state that the Wokwi model has one sensor even though the reference
    board allows three.

  Done when `python3 -m json.tool wokwi/diagram.json` succeeds and the
  table and wiring agree.

- [ ] **Bucket 2 — Driver, header, and CMake**

  Rename the sketch `libespidfcpp/include/espidfcpp/onewrire.hpp` to
  `onewire.hpp` and replace its contents with:

  - includes for `<array>`, `<cstddef>`, `<optional>`,
    `espidfcpp/gpio.hpp`, `utility/static_vector.hpp`, and
    `utility/temperature.hpp`;
  - `inline constexpr std::size_t kMaxDevices = 3;`
  - `using DeviceId = std::array<std::byte, 8>;`
  - `struct TemperatureSensorReading { DeviceId device_id_{};
    std::optional<utility::CentiCelsius> temperature_; };`
  - `using Readings =
    utility::static_vector<TemperatureSensorReading, kMaxDevices>;`
  - `class OneWire` with an `explicit OneWire(Gpio gpio) noexcept`
    constructor, deleted copy operations, a destructor, `void init()
    noexcept`, and `Readings read() noexcept`. There is no default
    constructor and no `create()` factory.

  Add `include/espidfcpp/detail/onewire_protocol.hpp`:

  - a `LineLike` concept requiring `bool reset() noexcept`,
    `void write_bit(bool) noexcept`, and `bool read_bit() noexcept`;
  - `template<LineLike Line> class OneWireProtocol`, constructed from a
    `Line&`, whose `Readings read() noexcept` runs discovery, one
    `SKIP ROM` conversion, and one scratchpad read per device;
  - the Dallas/Maxim CRC8 (reflected polynomial `0x8C`) and the family
    `0x28` filter;
  - the Dallas search with 1-based bit numbers, `last_discrepancy`,
    `last_zero`, and the rule that following a stored ROM `0` below
    `last_discrepancy` updates `last_zero`. This is the fix for the old
    HAL loop, which never updated the discrepancy on that path and stopped
    early on multi-device buses;
  - conversion from the raw scratchpad value to `CentiCelsius` with
    `raw * 100 / 16` in `int` arithmetic (no `int16_t` overflow).

  Add `src/onewire.cpp`:

  - an anonymous `GpioLine` implementing `reset()`, `write_bit()`, and
    `read_bit()` exactly like `hal_board/onewire.cpp`, using
    `esp_rom_delay_us()` and the `portENTER_CRITICAL` guard;
  - `OneWire::init()` configures the pin as `GPIO_MODE_INPUT_OUTPUT_OD`
    with the internal pull-up enabled and releases the line high; a driver
    error aborts through `ESP_ERROR_CHECK`;
  - `OneWire::read()` builds a `GpioLine` and delegates to
    `OneWireProtocol<GpioLine>`;
  - the destructor calls `gpio_reset_pin()` when `init()` succeeded.

  Update `libespidfcpp/CMakeLists.txt`:

  - add `src/onewire.cpp` to `ESPIDFCPP_SRCS`;
  - add both headers to `target_sources()`.

  Delete the misspelled `onewrire.hpp`.

  Done when `./scripts/dev.py build unit-tests/unit-tests-linux` and
  `./scripts/dev.py build unit-tests/unit-tests-esp32` both compile the
  new sources.

- [ ] **Bucket 3 — Host tests for the driver**

  Add `tests/libespidfcpptestcases/src/test_onewire.cpp` and list it in
  `test_srcs` for both targets.

  Include a bit-level fake line in the test source:

  - model one to three DS18B20s with a ROM ID, a raw scratchpad, and a
    correct or deliberately wrong CRC;
  - answer `reset()` with presence when at least one device exists;
  - implement `SEARCH ROM` by returning the wired-AND of each device bit
    and the wired-AND of its complement, so the protocol's search runs
    against real multi-device behaviour;
  - implement `MATCH ROM`, `SKIP ROM`, `CONVERT T`, and
    `READ SCRATCHPAD` by accumulating written bits and shifting read bits.

  Cases:

  - an empty bus returns no readings;
  - one device returns its ROM ID and converted temperature;
  - two devices and three devices are all discovered, in search order,
    which fails with the old HAL algorithm and passes with the corrected
    one;
  - a bad scratchpad CRC yields `std::nullopt` for that device;
  - a negative temperature converts correctly;
  - exactly `kMaxDevices` devices fit; the `static_vector` abort on a
    fourth is already covered by the `libutility` cases.

  Also cover the public class on both targets with a spare test pin from
  `hal/pin_map.hpp`:

  - `init()` leaves the line released high;
  - `read()` on a pin with no sensor returns an empty `Readings`;
  - the destructor resets the pin.

  Done when `./scripts/dev.py test-linux unit-tests/unit-tests-linux`
  passes.

- [ ] **Bucket 4 — Delete mcgowan's sensor stack and all DS18B20 reads**

  Delete these files and their entries in `mcgowan/main/CMakeLists.txt`:

  - `mcgowan/src/onewire_bus.cpp`
  - `mcgowan/src/ds18b20.cpp`
  - `mcgowan/src/sensor_manager.cpp`
  - `mcgowan/src/include/sensor.hpp`

  Rewire the callers so the firmware still builds and runs without
  sensor readings:

  - `configure_mode.cpp`: drop the `SensorManager` and its `init()`
    call; `make_snapshot()` returns a snapshot with an empty sensor list;
    remove the first-boot ROM-ID seeding of the mapping table.
  - `run_mode.cpp`: drop the `SensorManager`, the cached/discovered ROM
    logic, and the sensor conversion wait; `make_record()` writes
    `kTempNull` into all three temperature slots; the batch upload builds
    an empty sensor-name list and null temperatures.
  - `https_server.hpp`: remove the `ReadingList sensors` member from
    `ScanSnapshot` and the `sensor.hpp` include.
  - `config_page.cpp` and its tests: render the `/scan` response and the
    mapping table for an empty sensor list, without dereferencing
    `ScanSnapshot::sensors`.
  - `logic/rtc_state.hpp`: remove the now-unused `rom_ids` member and
    update `liblogictestcases` that referenced it.
  - `liblogictestcases/test_config_page.cpp`: stop using the
    `thermo::DS18B20Reading` alias that lived in `sensor.hpp`; use
    `thermo::hal::DS18B20Reading` directly if the case still needs it.

  Keep the payload schema: samples carry the three temperature slots as
  `null`, so a later task can restore readings without a wire-format
  change.

  Done when `./scripts/dev.py build unit-tests/unit-tests-esp32` and
  `./scripts/dev.py test-linux unit-tests/unit-tests-linux` pass, and no
  mcgowan source names `OneWireBus`, `Ds18b20`, or `SensorManager`.

- [ ] **Bucket 5 — Remove 1-Wire from the HAL**

  Delete:

  - `components/hal/hal_board/include/hal_board/onewire.hpp`
  - `components/hal/hal_board/onewire.cpp`
  - `components/hal/hal_stub/include/hal_stub/onewire.hpp`
  - `components/hal/hal_stub/onewire_stub.cpp`
  - `components/hal/hal_common/include/hal/onewire_types.hpp`
  - `components/hal/tests/test-hal-stub/main/test_hal_onewire.cpp`

  Update the board vocabulary and implementations:

  - `hal/board_types.hpp`: remove `BoardPins::one_wire` and both
    `OneWireLike` requirements from `BoardLike`;
  - `hal_board/board.hpp` and `.cpp`: remove the `one_wire_` member, the
    accessors, and its `init()` call;
  - `hal_stub/board_stub.hpp` and `.cpp`: the same;
  - `hal_board/CMakeLists.txt` and `hal_stub/CMakeLists.txt`: remove the
    deleted sources and headers;
  - `hal_common/CMakeLists.txt`: update the comment that mentions
    `OneWireLike`.

  Update the tests:

  - `test-hal-common/main/test_hal_board_types.cpp`: drop the fake
    `one_wire()` accessor and the `kWireBus` default assertion;
  - `test-hal-stub/main/test_hal_board.cpp`: drop the 1-Wire cases;
  - the HAL test `CMakeLists.txt` files: remove deleted case sources.

  Keep `hal/ds18b20_types.hpp`: `RomId`, `DS18B20Reading`, and
  `kMaxSensors` are still application vocabulary used by `liblogic`.
  After Bucket 4 nothing uses `RomIdList` or `ReadingList`, so they go
  with `onewire_types.hpp`.

  Update docs that describe the removed contract:

  - `components/hal/AGENTS.md`: remove the 1-Wire list and concept text;
  - `components/utility/AGENTS.md`: remove the `OneWireLike` rationale;
  - any `.opencode` skill text that names `OneWireLike` or the HAL
    1-Wire bus.

  Done when `./scripts/dev.py test-linux unit-tests/unit-tests-linux`
  and `./scripts/dev.py build unit-tests/unit-tests-esp32` pass, and
  `rg 'OneWireLike|one_wire|hal_board/onewire|hal_stub/onewire'` finds
  nothing under `components/hal`.

## Deviations
