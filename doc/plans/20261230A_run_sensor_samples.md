# Run-mode sensor samples

**Goal.** Run mode uploads the chip temperature plus named DS18B20 temperatures
in the existing JSON payload, reuses the boot-time scan, and falls back to a
chip-only upload when the 1-Wire bus scan fails.

**Core decision.** Build the sample from the one boot scan and persisted
mappings: mapped sensors in mapping order (absent or unreadable sensors carry
`kTempNull`), then unmapped detected sensors in discovery order with ROM-ID
names; a failed scan produces no sensor readings.

All paths are relative to the repository root.

## Buckets

Implementation follows `.opencode/skills/plan_execution/SKILL.md`. Stop for
review after each bucket.

- [ ] 1. Add the pure sensor-sample builder and host tests
  - Add `components/logic/liblogic/include/logic/sensor_sample.hpp` and
    `components/logic/liblogic/src/sensor_sample.cpp`.
  - List the new header in the header `target_sources` list and the new
    source in `SRCS` in `components/logic/liblogic/CMakeLists.txt`.
  - Declare this pure function in `logic/sensor_sample.hpp`:

    ```cpp
    [[nodiscard]] SensorsSample build_sensors_sample(
        std::chrono::sys_seconds sample_time,
        utility::CentiCelsius chip_temperature,
        SensorNameMappings const& mappings,
        std::expected<espidfcpp::Ds18b20Readings,
                      espidfcpp::Ds18b20Error> const& scan) noexcept;
    ```

  - Implement these rules in `build_sensors_sample`:
    - Copy `sample_time` and `chip_temperature` into the returned sample.
    - If `scan` has no value, return with `temperature_sensors_` empty.
    - Otherwise, for each mapping in `mappings` order, find the reading with
      the same `device_id_`:
      - use `effective_sensor_name(mapping)` for the name;
      - use the reading's temperature when present;
      - use `CentiCelsius{kTempNull}` when the device is absent or its
        temperature is unreadable;
      - append one `SensorReading` in mapping position.
    - Then iterate the readings in discovery order. Skip any device already in
      `mappings`. For each remaining device, while
      `temperature_sensors_` is not full:
      - use `normalize_sensor_name(reading.device_id_, {})` for the ROM-ID
        name;
      - use the reading's temperature or `CentiCelsius{kTempNull}` when
        unreadable;
      - append after all mapped readings.
    - With the boot mapping update every detected device is already mapped, so
      the unmapped fallback normally only applies when the helper is called
      directly; the capacity guard keeps it from aborting.
  - Add `components/logic/tests/liblogictestcases/test_sensor_sample.cpp` and
    list it in `components/logic/tests/liblogictestcases/CMakeLists.txt`.
  - Cover these cases in the test file:
    - a failed scan yields the chip temperature and an empty sensor list;
    - mapped readable sensors keep mapping order and temperatures;
    - a mapped but absent sensor appears as `kTempNull` in its mapping slot;
    - a mapped but unreadable sensor appears as `kTempNull` in its slot;
    - an unmapped readable sensor is appended after mapped readings with its
      uppercase ROM-ID name, in discovery order;
    - an unmapped unreadable sensor is appended with `kTempNull`;
    - blank or space-padded mapping names resolve through
      `effective_sensor_name`;
    - sample time and chip temperature are preserved.
  - Definition of done: `./scripts/dev.py test-linux
    unit-tests/unit-tests-linux` passes, including the new cases.

- [ ] 2. Reuse the boot scan in Run mode and build the sample
  - In `components/logic/liblogic/include/logic/application.hpp` and
    `components/logic/liblogic/src/application.cpp`:
    - Change `update_sensor_configuration()` and `initialize_state()` to
      return `std::expected<espidfcpp::Ds18b20Readings,
      espidfcpp::Ds18b20Error>`.
    - On a successful scan, merge the mappings, persist them when changed,
      and return the readings. On a failed scan, keep the existing error log
      and return the error with mappings untouched.
    - Change `application_main()` so a failed boot scan no longer skips Run
      mode: keep `mark_running_image_valid()`, let Configure mode ignore the
      scan result, and call `run_state(sensor_scan)` for Run mode. Remove the
      old Run-mode error-sleep branch.
    - Change `run_state()` to accept the scan result and remove any second
      sensor scan. Keep the existing station, NTP, POST, OTA, and sleep order;
      a failed scan still follows the normal cycle with a chip-only sample.
    - Change `get_measurements()` to accept the scan result, read the chip
      temperature and timestamp as today, log per-sensor warnings, and fill
      the sample with `build_sensors_sample(...)`.
    - Logging rules:
      - the bus scan error is already logged at error level by
        `update_sensor_configuration()`; do not log it twice in `run_state()`;
      - when the scan succeeds, log each unreadable sensor at warning level
        with its ROM ID;
      - log each detected sensor missing from `sensor_name_mappings_` at
        warning level with its ROM ID;
      - do not modify or persist mappings during Run-mode sample building.
  - Keep Configure mode, reset handling, OTA, and payload formatting unchanged.
  - Definition of done: `./scripts/dev.py build mcgowan` and
    `./scripts/dev.py test-linux unit-tests/unit-tests-linux` pass; code
    inspection shows one DS18B20 scan per wake cycle and a chip-only sample
    when that scan fails.

- [ ] 3. Run the repository quality gates
  - Run the quality checks required by the `quality_checks` skill, including
    `./scripts/dev.py test-linux`, `./scripts/dev.py build mcgowan`, and
    `./scripts/dev.py qc`.
  - Fix every finding in the changed code and rerun the affected gate.
  - Definition of done: all gates pass and the final diff contains only the
    sensor-sample builder, its tests, and the Run-mode wiring.

## Deviations
