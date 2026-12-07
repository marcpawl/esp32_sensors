# Scale-tagged Celsius temperature type

## Goal

Make it impossible to misread `ChipTemperature`'s hundredths-of-a-degree
`std::int16_t` as plain degrees at the sensor boundary.

## Core decision

Carry the scale in the type — `Temperature<Exponent>`, where the exponent is
the power of ten (e.g. `-2` means hundredths) — and put that pure value type in
`libutility`, the lowest layer, so `libespidfcpp` and `liblogic` both depend
downward on it.

## Context

- `espidfcpp::ChipTemperature::read()` currently returns
  `std::expected<std::int16_t, esp_err_t>`, documented as hundredths of a
  degree. Callers see only `int16_t`; nothing in the type says "not degrees".
- The same hundredths encoding also appears in `logic::SampleRecord`,
  `logic::SensorReadings`, and `format_temp_c_x100()`. This plan deliberately
  changes **only** the chip-sensor boundary; those stay `std::int16_t`.
- Layers: `libutility` depends on nothing. `libespidfcpp` requires it.
  A non-type template parameter keeps the type header-only and allocation-free.
- The firmware has exceptions and RTTI disabled; the type is a plain value with
  no failure states.

## Buckets

- [x] **1. Add the value type and its tests**
  - New header `components/utility/libutility/include/utility/temperature.hpp`:
    - `namespace thermo::utility`, `#pragma once`, repository include-block
      order, 80 columns.
    - `template<int Exponent> class Temperature` with
      `static_assert(-2 <= Exponent && Exponent <= 0, ...)`. `-2` is
      hundredths, `-1` tenths, `0` whole degrees.
    - Private member `std::int16_t raw_ = 0;` (default zero, trivially
      copyable).
    - `constexpr Temperature() noexcept = default;`
    - `explicit constexpr Temperature(std::int16_t raw) noexcept;`
    - `[[nodiscard]] constexpr std::int16_t raw() const noexcept;`
    - `[[nodiscard]] constexpr double celsius() const noexcept;` — returns
      `raw / 10^(-Exponent)` as `double`, exact for every `int16_t` value.
    - Aliases: `using CentiCelsius = Temperature<-2>;`,
      `using DeciCelsius = Temperature<-1>;`, `using Celsius = Temperature<0>;`
    - No comparison operators, no arithmetic between scales, no formatting, no
      sentinel state.
  - Register the header in `components/utility/libutility/CMakeLists.txt`
    `target_sources`.
  - New `components/utility/tests/libutilitytestcases/test_temperature.cpp` and
    add it to `test_srcs` in that directory's `CMakeLists.txt`. Cover:
    default construction is raw 0 / `0.0`; explicit construction preserves the
    raw value; `CentiCelsius{2350}` is `23.5`, `CentiCelsius{-500}` is `-5.0`,
    `CentiCelsius{0}` is `0.0`, the extreme `-32768` is `-327.68`; one case each
    for `DeciCelsius` and `Celsius`; `raw()` round-trips.
  - **Done when:** `./scripts/dev.py test-linux unit-tests/unit-tests-linux`
    passes.

- [x] **2. Adopt the type in `ChipTemperature`**
  - `components/espidfcpp/libespidfcpp/include/espidfcpp/chip_temperature.hpp`:
    include `"utility/temperature.hpp"` in the project include group; change
    `read()` to return `std::expected<utility::CentiCelsius, esp_err_t>` and
    update its comment.
  - `src/chip_temperature.cpp`: `to_x100()` returns
    `utility::CentiCelsius`, and `read()` returns it. No other behaviour change.
  - `tests/libespidfcpptestcases/src/test_chip_temperature.cpp`: update the
    `ChipTemperatureApi` concept to expect
    `std::expected<utility::CentiCelsius, esp_err_t>`; `expect_reading()`
    compares `reading.value().raw()` with the expected `int16_t`.
  - `tests/libespidfcpptestcases/src/test_chip_temperature_board.cpp`: compare
    `reading.value().raw()` in the range assertions.
  - **Done when:** `./scripts/dev.py test-linux unit-tests/unit-tests-linux`
    passes, and no `int16_t` is returned from `read()`.

- [x] **3. Comments and quality gates**
  - Update `components/logic/liblogic/include/logic/sensor_readings.hpp`'s
    `chip_temperature` comment so it names
    `utility::CentiCelsius`/`ChipTemperature::read()` without changing the
    field's `std::int16_t` type. Adjust any stale "hundredths" wording in the
    chip-temperature headers if it no longer matches.
  - Run and fix: `./scripts/dev.py format` on changed files,
    `./scripts/dev.py build unit-tests/unit-tests-linux`, and
    `./scripts/dev.py test-linux unit-tests/unit-tests-linux`. If the board is
    attached, also `./scripts/dev.py test-esp32 unit-tests/unit-tests-esp32`.
  - **Done when:** every gate passes with no new warnings.

## Deviations

- **Bucket 3:** `logic::SensorReadings` was created in the stashed working
  tree, not on `v0.1`, so its header does not exist on this branch. The comment
  edit was skipped and `src/chip_temperature.cpp`'s header comment was updated
  to name `utility::CentiCelsius` instead. The `SensorReadings` comment can be
  updated when that file lands on a branch with the rest of its work.

