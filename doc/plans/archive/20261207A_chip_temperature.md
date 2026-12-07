# Move chip temperature into `espidfcpp`

## Goal

Add an `espidfcpp::ChipTemperature` wrapper (ported from the hardware HAL)
with a `hal_stub` software implementation of the ESP-IDF temperature-sensor
driver and adapted tests. The wrapper reports read failures out of band with
`std::expected`, so a later step can use it in config and run and then delete
the HAL class.

## Core decision

Host tests control the fake die temperature through a test-only setter on the
mocked ESP-IDF driver. `read()` returns
`std::expected<std::int16_t, esp_err_t>` and never encodes a failure as an
in-band temperature value; `init()` keeps its dedicated `esp_err_t` status.

## Scope

- Add the wrapper, the host driver model, and the tests.
- Report read failures with `std::expected`; never map a failure to `0`.
- Do not wire the wrapper into config or run yet.
- Do not remove the `hal_board` / `hal_stub` `ChipTemperature` classes.
- Do not change the `hal_common` chip-temperature vocabulary.

## Background

The files to port are:

- `components/hal/hal_board/include/hal_board/chip_temperature.hpp`
- `components/hal/hal_board/chip_temperature.cpp`
- `components/hal/tests/test-hal-stub/main/test_hal_chip_temperature.cpp`

No `hal_board` testcases exist for this device. The only cases are the stub
suite above, and they use the stub-only `set_celsius()`, so they must be
adapted. The hardware class is also **not** idempotent on `init()`: the real
driver allows one installed sensor and returns `ESP_ERR_INVALID_STATE` on a
second install, so the old "idempotent" case is replaced rather than copied.

The port is not a byte-for-byte copy: `read()` changes from `std::int16_t`
with `0` on error to `std::expected<std::int16_t, esp_err_t>`. The repository
already uses this shape in `HttpClient::probe`, `NtpClient::sync`, and
`WifiRadio::ap_ip_address`, so the new wrapper follows the same pattern.

`libespidfcpp` builds for both `linux` and the chip. `esp_driver_tsens` is
usable only on the chip. The established host-driver pattern is a mirrored
header under `components/hal/hal_stub/include/` plus a `*_stub.cpp`
implementation; see `driver/gpio.h` and `gpio_stub.cpp`.

Decisions agreed before implementation:

- The wrapper is default-constructed, then `init()` / `read()`; there is no
  `create()` factory and no `set_celsius()` on it.
- `read()` returns `std::expected<std::int16_t, esp_err_t>`; a driver failure
  becomes `std::unexpected(err)`, never an in-band `0`.
- `init()` stays `esp_err_t`: it returns no value and already has a dedicated
  error channel.
- The wrapper does not include `hal/chip_temperature_types.hpp` and has no
  `ChipTemperatureLike` assertion.
- Full cases run on `linux`; a separate on-target smoke case runs on the
  chip.
- The wrapper keeps hardware behavior, including the single-install rule.

## Setup

- [x] Cut `devpy/espidfcpp-chip-temperature` from `v0.1`.
- [x] Add the no-in-band-signaling rule to the `cpp-coding-standards` skill:
      an API we own never reports failure through its value; third-party APIs
      are adapted at the boundary.

## Buckets

### 1. Host temperature-sensor driver model

- [x] Add `components/hal/hal_stub/include/driver/temperature_sensor.h`.
  - Mirror the ESP-IDF 6.1 surface actually used, not the interrupt API.
  - The mirror is self-contained: it must not include the real
    `hal/temperature_sensor_types.h`, because on `linux`
    `esp_hal_ana_conv` is empty and that header pulls SoC-only headers.
  - Declare, inside the usual `extern "C"` guard and NOLINT markers:
    - `temperature_sensor_clk_src_t` as an enum with
      `TEMPERATURE_SENSOR_CLK_SRC_DEFAULT = 0`;
    - `temperature_sensor_handle_t` as
      `struct temperature_sensor_obj_t *`;
    - `temperature_sensor_config_t` with `int range_min`,
      `int range_max`, `temperature_sensor_clk_src_t clk_src`, and
      `struct { uint32_t allow_pd; } flags`;
    - `TEMPERATURE_SENSOR_CONFIG_DEFAULT(min, max)` with the same
      designated-initializer shape as ESP-IDF;
    - `temperature_sensor_install`, `temperature_sensor_uninstall`,
      `temperature_sensor_enable`, `temperature_sensor_disable`, and
      `temperature_sensor_get_celsius`.
  - Include only `<stdint.h>` and `"esp_err.h"`.
- [x] Add `components/hal/hal_stub/temperature_sensor_stub.cpp`.
  - Match the real driver's single-install FSM:
    - `install`: null args -> `ESP_ERR_INVALID_ARG`; already installed ->
      `ESP_ERR_INVALID_STATE`; otherwise store the handle and return
      `ESP_OK`.
    - `enable`: null -> `ESP_ERR_INVALID_ARG`; not installed or already
      enabled -> `ESP_ERR_INVALID_STATE`; otherwise mark enabled.
    - `disable`: null -> `ESP_ERR_INVALID_ARG`; not enabled ->
      `ESP_ERR_INVALID_STATE`; otherwise mark installed/disabled.
    - `get_celsius`: null handle or null out -> `ESP_ERR_INVALID_ARG`; not
      enabled -> `ESP_ERR_INVALID_STATE`; a test-injected error -> that
      error; otherwise write the software reading.
    - `uninstall`: null -> `ESP_ERR_INVALID_ARG`; not installed or still
      enabled -> `ESP_ERR_INVALID_STATE`; otherwise clear the handle.
  - Keep one software reading, default `25.0f` °C, in function-local static
    state. No heap.
  - Represent enabled/disabled with `enum class` state, not `bool`.
  - Define the C functions with `extern "C"`, following `gpio_stub.cpp`.
- [x] Add
      `components/hal/hal_stub/include/hal_stub/temperature_sensor_stub.hpp`
      with the test-only hooks:
  - `void temperature_sensor_stub_reset() noexcept;`
    forces the model back to uninstalled, `25.0f` °C, and no injected error.
  - `void temperature_sensor_stub_set_celsius(float celsius) noexcept;`
    sets the value `temperature_sensor_get_celsius` returns.
  - `void temperature_sensor_stub_set_read_error(esp_err_t error) noexcept;`
    makes the next `temperature_sensor_get_celsius` calls return `error`;
    pass `ESP_OK` to clear it. The header includes the wrapped
    `"esp_err.h"` for the type.
- [x] Wire the new source into `SRCS` and both headers into
      `target_sources()` in `components/hal/hal_stub/CMakeLists.txt`.
- [x] Update the comment block in that CMake file to name the temperature
      driver model alongside the GPIO and WiFi ones.

**Done when:** the host build compiles `hal_stub` with the new model, and the
mirrored header satisfies the include spelling `driver/temperature_sensor.h`.

### 2. `espidfcpp::ChipTemperature` wrapper

- [x] Add the wrapper header
      `components/espidfcpp/libespidfcpp/include/espidfcpp/chip_temperature.hpp`
  - Copy the `hal_board` header; change the namespace to
    `thermo::espidfcpp`.
  - Remove `#include "hal/chip_temperature_types.hpp"` and the
    `static_assert(ChipTemperatureLike<...>)`.
  - Keep the wrapped `"esp_err.h"` include, the deleted copy operations,
    `init()`, and the opaque `void* sensor_`.
  - Do not keep the `hal_board` defaulted move: it copies the owning handle,
    so both objects would uninstall it. Delete the move constructor.
  - Drop `create()`: the class is default-constructed, so the factory adds
    nothing.
  - Add `<cstdint>` and `<expected>`.
  - Change the `read()` declaration to
    `[[nodiscard]] std::expected<std::int16_t, esp_err_t> read() noexcept;`.
  - Update the file comment: it is the ESP-IDF wrapper, not the HAL device,
    and `read()` reports failures out of band.
- [x] Add `components/espidfcpp/libespidfcpp/src/chip_temperature.cpp`.
  - Copy the `hal_board` source; change the namespace to
    `thermo::espidfcpp`.
  - Keep `kRangeMinC = -10`, `kRangeMaxC = 80`, `to_x100()`, the destructor,
    `init()`, and the `assert` that `init()` ran before `read()`.
  - Change `read()` to return
    `std::expected<std::int16_t, esp_err_t>`: on a driver error return
    `std::unexpected(err)`, never `0`; on success return the value.
  - Add `<expected>` to the standard include group.
- [x] Update `components/espidfcpp/libespidfcpp/CMakeLists.txt`.
  - Add `"src/chip_temperature.cpp"` to `ESPIDFCPP_SRCS`.
  - Add the new header to `target_sources(${COMPONENT_LIB} PRIVATE ...)`.
  - Add `set(TSENS_DEPENDENCY "")` in the `linux` block and
    `set(TSENS_DEPENDENCY esp_driver_tsens)` in the `else()` block.
  - Add `${TSENS_DEPENDENCY}` to `PRIV_REQUIRES`.
  - Explain in the comment block that the source includes the driver header,
    that the chip uses `esp_driver_tsens`, and that the host header comes
    from `hal_stub`.

**Done when:** `libespidfcpp` builds for `linux` and for ESP32-S3 with no new
warnings.

### 3. Ported tests

- [x] Add the host case file
      `components/espidfcpp/tests/libespidfcpptestcases/src/test_chip_temperature.cpp`
  - Append it to the `linux` `list(APPEND test_srcs ...)` block in
    `components/espidfcpp/tests/libespidfcpptestcases/CMakeLists.txt`.
  - Include `espidfcpp/chip_temperature.hpp`,
    `hal_stub/temperature_sensor_stub.hpp`, and `unity.h`.
  - `init_sensor(sensor)` resets the mocked driver, then calls `init()` on the
    caller's `ChipTemperature` and asserts `ESP_OK`. The helper initializes in
    place because the class is not movable.
  - Port the existing cases with these adaptations:
    - The sensor is a default-constructed `ChipTemperature`; the class has
      no factory.
    - `init()` installs once; a second `init()` returns
      `ESP_ERR_INVALID_STATE` (replaces the stub-only idempotence case).
    - The default reading is `2500` after reset: assert
      `read().has_value()`, then compare `.value()`.
    - `temperature_sensor_stub_set_celsius(23.50f)` reads `2350`;
      `-5.00f` reads `-500`.
    - Repeated setter calls keep the last value: `10.00f`, `40.00f`,
      `30.50f` -> `3050`.
    - `0.0f` is a valid reading.
    - `read()` reports a driver failure out of band:
      `temperature_sensor_stub_set_read_error(ESP_FAIL)`, then assert
      `read()` has no value and `.error()` is `ESP_FAIL`. This is the case
      that used to be an in-band `0`.
    - A test-local concept checks that the type is default-constructible and
      not movable, has `init()`, and has a `read()` that yields exactly
      `std::expected<std::int16_t, esp_err_t>`; do not include `hal_common`.
  - Use a non-const `ChipTemperature` in the reading cases because
    `read()` is non-const. Tag every case `[espidfcpp_chip_temperature]`.
- [x] Add the chip smoke case file
      `components/espidfcpp/tests/libespidfcpptestcases/src/test_chip_temperature_board.cpp`
  - Append it to the non-`linux` `list(APPEND test_srcs ...)` block in the
    same CMake file.
  - Create and `init()` a sensor, assert `ESP_OK`, then assert
    `read().has_value()` and that `.value()` is within a plausible die range
    such as `-4000` to `12500` x100 °C.
  - Do not use the host-only setter. Tag the case
    `[espidfcpp_chip_temperature]`.

**Done when:** `./scripts/dev.py test-linux` passes and
`./scripts/dev.py build unit-tests/unit-tests-esp32` succeeds.

### 4. Quality gates and stale comments

- [x] Run `./scripts/dev.py pycodestyle`.
- [x] Run `./scripts/dev.py format`.
- [x] Run `./scripts/dev.py format-check`.
- [x] Run `./scripts/dev.py build`.
- [x] Run `./scripts/dev.py build --analyzer`.
- [x] Run `./scripts/dev.py clang-tidy`.
- [x] Run `./scripts/dev.py test-linux`.
- [x] Run `./scripts/dev.py test-esp32 unit-tests/unit-tests-esp32`; a board
      was attached, and the on-target suite passed with the real sensor case.
- [x] Update any nearby comment the new files make stale, especially the
      `hal_stub` and `libespidfcpp` CMake comment blocks.
- [x] Leave `components/hal/AGENTS.md` and the `platform_layers` skill
      unchanged unless a gate or a reviewer asks for the broader dependency
      documentation cleanup already tracked in `BACKLOG.md`.

**Done when:** every available gate passes and no unrelated files changed.

## Working agreement

- Implement one bucket at a time and stop for review after each.
- Commit each bucket's code and its plan tick together with `git commit -F`.
- Record any change to a bucket or its work under `## Deviations` in the
  same commit that caused it.

## Deviations

- The host case helper initializes a caller-owned `ChipTemperature` in place:
  the wrapper is non-movable, so a `make_sensor()` that returned one by value
  would not compile. The plan now names it `init_sensor(sensor)`.