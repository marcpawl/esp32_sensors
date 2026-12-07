# Remove chip temperature from the HAL

## Goal

Remove the HAL's `ChipTemperature` device, its shared vocabulary, and its
tests, so the HAL no longer owns chip temperature and only the new
`espidfcpp` wrapper plus its driver stubs remain.

## Core decision

Chip temperature stops being a HAL device: the aggregate boards no longer own
or expose it, and `BoardLike` no longer requires it. Nothing outside the HAL
calls `chip_temperature()`, and `Board::init_all()` simply initializes the
remaining devices, so runtime behavior is unchanged.

## Scope

- Delete the `hal_board` and `hal_stub` `ChipTemperature` classes, the
  `hal_common` concept, and their tests.
- Remove the device from both aggregate boards and from `BoardLike`.
- Keep the new host driver model: `driver/temperature_sensor.h`,
  `temperature_sensor_stub.cpp`, and
  `hal_stub/temperature_sensor_stub.hpp`. The `espidfcpp` host tests use it.
- Do not touch `espidfcpp::ChipTemperature` or its tests.
- Do not wire the wrapper into config or run; that remains separate work.

## Background

The device to remove is the one copied to `espidfcpp` in
`doc/plans/archive/20261207A_chip_temperature.md`. It is still a HAL device in
the base of this branch:

- `components/hal/hal_common/include/hal/chip_temperature_types.hpp` — the
  `ChipTemperatureLike` concept, required by `BoardLike`.
- `components/hal/hal_board/chip_temperature.cpp` and its header.
- `components/hal/hal_stub/chip_temperature_stub.cpp` and its header.
- Both aggregate boards own one and expose `chip_temperature()`;
  `init_all()` initializes it first.

No caller outside the HAL uses `chip_temperature()`: the firmware, logic,
simulator, and the `espidfcpp` wrapper do not. The device is therefore dead
code once the HAL stops exposing it.

The devices' dedicated stub cases live in
`components/hal/tests/test-hal-stub/main/test_hal_chip_temperature.cpp`; the
aggregate board tests and the `BoardLike` model board also use the device.
`hal_board` requires `esp_driver_tsens` only for `chip_temperature.cpp`.

## Buckets

### 1. Remove the HAL device's test coverage

- [x] Delete
      `components/hal/tests/test-hal-stub/main/test_hal_chip_temperature.cpp`.
- [x] Remove that source from the `test_srcs` list in
      `components/hal/tests/test-hal-stub/main/CMakeLists.txt`.
- [x] In `components/hal/tests/test-hal-stub/main/test_hal_board.cpp`:
  - remove the `hal_stub/chip_temperature.hpp` include and any alias only the
    removed cases used;
  - remove the `chip_temperature() is a live stub device` case;
  - drop the chip-temperature assertion from the const-accessor case;
  - update the file comment so it no longer lists chip temperature or
    `set_celsius()` as an aggregate-board device.

**Done when:** the `linux` build of the `hal_stub` test project succeeds and
its suite passes without the deleted cases.

### 2. Remove the device and its vocabulary from the HAL

- [x] Delete `components/hal/hal_common/include/hal/chip_temperature_types.hpp`
      and remove it from `target_sources()` in
      `components/hal/hal_common/CMakeLists.txt`.
- [x] Delete:
  - `components/hal/hal_board/chip_temperature.cpp`
  - `components/hal/hal_board/include/hal_board/chip_temperature.hpp`
  - `components/hal/hal_stub/chip_temperature_stub.cpp`
  - `components/hal/hal_stub/include/hal_stub/chip_temperature.hpp`
- [x] In `components/hal/hal_common/include/hal/board_types.hpp`:
  - remove the `hal/chip_temperature_types.hpp` include;
  - remove the two `ChipTemperatureLike` requirements from `BoardLike` and
    reword the comment above them for the 1-Wire accessors only;
  - remove the "chip-temperature sensor has no pin" sentence from the
    `BoardPins` comment.
- [x] In `components/hal/hal_board`:
  - remove `chip_temperature.cpp` and the header from `CMakeLists.txt`, and
    drop the now-unused `esp_driver_tsens` requirement;
  - in `include/hal_board/board.hpp`, remove the include, both
    `chip_temperature()` accessors, and the member; reword the class comment
    to name only the 1-Wire bus;
  - in `board.cpp`, drop the member initializer and the chip-temperature
    `init()` call from `init_all()`.
- [x] In `components/hal/hal_stub`:
  - remove `chip_temperature_stub.cpp` from `SRCS` and the header from
    `target_sources()` in `CMakeLists.txt`; keep the temperature-sensor
    driver model entries;
  - in `include/hal_stub/board_stub.hpp`, remove the include, both
    accessors, and the member; reword the comments that name the device;
  - in `board_stub.cpp`, drop the member initializer and the
    chip-temperature `init()` call from `init_all()`.
- [x] In `components/hal/tests/test-hal-common/main/test_hal_board_types.cpp`,
      remove the chip-temperature include, alias, accessors, and member from
      the model board, so it still satisfies the reworded `BoardLike`.
- [x] Update the comments in
      `components/hal/tests/test-hal-common/CMakeLists.txt` and
      `main/CMakeLists.txt` that cite `ChipTemperature` as a concrete device
      type.
- [x] Leave `components/hal/AGENTS.md` unchanged: it does not name the
      device, and the generic header-pair contract still holds for 1-Wire.

**Done when:** no `ChipTemperature` or `chip_temperature` reference remains
outside `espidfcpp` and the archived plans; `grep` confirms it; the `linux`
build and the `hal_common` / `hal_stub` suites pass.

### 3. Quality gates

- [ ] Run `./scripts/dev.py pycodestyle`.
- [ ] Run `./scripts/dev.py format`.
- [ ] Run `./scripts/dev.py format-check`.
- [ ] Run `./scripts/dev.py build`.
- [ ] Run `./scripts/dev.py build --analyzer`.
- [ ] Run `./scripts/dev.py clang-tidy`.
- [ ] Run `./scripts/dev.py test-linux`.
- [ ] Run `./scripts/dev.py test-esp32 unit-tests/unit-tests-esp32` if the
      board is attached; note it in the bucket result if it was skipped.

**Done when:** every available gate passes and no unrelated files changed.

## Working agreement

- Implement one bucket at a time and stop for review after each.
- Commit each bucket's code and its plan tick together with `git commit -F`.
- Record any change to a bucket or its work under `## Deviations` in the
  same commit that caused it.

## Deviations
