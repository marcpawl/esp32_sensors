# Sensor detection status on the config page

**Goal.** During setup in Configure mode, the config page lets the
installer verify at a glance — from a fresh 1-Wire scan on each page
load — which DS18B20 sensors are present and readable, present but
unreadable, known from before but now absent, or never seen (empty
capacity, of the board max 3), so a wiring/sensor fault is spotted
on-site instead of surfacing later as missing data.

**Core decision.** Whether to fix/replace a sensor's wiring now, or
proceed — save and leave Configure mode — accepting the detected set
as-is. The indication is advisory only; it never blocks saving (having
fewer than 3 sensors is legitimate).

All paths are relative to the repository root.

## Background

- The config page's sensor section today renders only the persisted
  name mappings, with no presence information:
  - `append_sensor_name_mappings_section` in
    `components/logic/liblogic/src/web/configuration_page.cpp` prints
    a ROM ID + editable name per mapping, or the text
    `No sensors have been discovered yet.` when there are none.
  - `render_form(ConfigurationData const&, ConfigurationErrors const&,
    Page&)` in
    `components/logic/liblogic/include/logic/web/configuration_page.hpp`
    receives no scan result.
- Mappings are persisted in the `sensor_names` NVS blob
  (`ConfigurationData::sensor_name_mappings_` in
  `components/logic/liblogic/include/logic/configuration_data.hpp`),
  capacity `espidfcpp::kMaxDs18b20Devices`, which is
  `hardware_config::onewire_max_sensors` = 3
  (`components/hwconfig/include/hwconfig/hwconfig.hpp`).
- Detection happens once at boot:
  `Application::update_sensor_configuration()` in
  `components/logic/liblogic/src/application.cpp` calls
  `board_.sensors().read()`, merges the result into the mappings with
  `thermo::logic::update_sensor_configuration` (declared in
  `components/logic/liblogic/include/logic/sensor_configuration.hpp`),
  and persists on change. Mappings for absent sensors are kept, except
  that a full table replaces the first absent entry in place.
- `espidfcpp::Ds18b20::read()`
  (`components/espidfcpp/libespidfcpp/include/espidfcpp/ds18b20.hpp`)
  discovers every device, runs a bus-wide conversion, and returns
  `Ds18b20Readings`: `device_id_` plus an optional `CentiCelsius`
  temperature. An empty temperature means the device was discovered
  but its scratchpad was unreadable.
- `ConfigurationWeb`
  (`components/logic/liblogic/include/logic/web/configuration_web.hpp`)
  is constructed in `configure_state()` with the HTTP server, the
  `ConfigurationData&`, and the `WifiRadio&`. Its `GET /` handler
  renders `active_->data_`; its rejected-`POST /config` path
  re-renders the submitted candidate with field errors. The host
  suites never construct `ConfigurationWeb`, so page behaviour is
  tested through the pure renderer.
- `Board::sensors()` returns `Ds18b20&`
  (`components/logic/liblogic/include/logic/board.hpp`), and the
  `Board` outlives the `ConfigurationWeb` local in `configure_state()`.
- Temperatures format with
  `thermo::logic::format_temp_c_x100(std::int16_t)` in
  `components/logic/liblogic/include/logic/temp_format.hpp`
  (one decimal place, e.g. `24.0`), taking `CentiCelsius::raw()`.
- `write_configuration_fields(data, {ConfigurationField::kSensorNames})`
  persists only the sensor-name blob
  (`components/logic/liblogic/src/configuration_data.cpp`).
- The page script posts only changed named inputs and compares
  against `defaultValue`; placeholder rows must therefore have no
  named input, and known-sensor rows keep today's input names
  (`sensor_name_<ROMID>`).
- The rendered page is a fixed-capacity `Page`
  (`configuration_page::kPageCapacity`); the existing test
  `three maximum-length names fit the page` guards the worst case.

## Decisions

- Status is shown per sensor row, with an icon glyph beside the text:
  - `✓ Detected` — in the scan, with a readable temperature.
  - `⚠ Detected — unreadable` — in the scan, but no valid temperature.
  - `✗ Not detected` — a known mapping absent from the scan.
  - `○ No sensor` — an empty placeholder slot (below).
- The Temperature column shows the scan's reading for readable
  sensors (e.g. `23.5 °C`, via `format_temp_c_x100(...raw())` plus
  a literal ` °C`), and `—` for every other row.
- Empty slots = `kMaxDs18b20Devices` − number of known mappings after
  the page-load merge. They appear as placeholder rows filling the
  table to the board max, with cells:
  - ROM ID: `—`
  - Name: `(no sensor)` as plain text (no input element)
  - Status: `○ No sensor`
  - Temperature: `—`
- Known-but-absent sensors keep their ROM ID cell and editable name
  input exactly as today; only the Status and Temperature columns
  are added. Table column order: ROM ID, Name, Status, Temperature.
- Each `GET /` (after the existing method/URI guards pass) performs
  a fresh `Ds18b20::read()`, merges it into the saved mappings with
  `update_sensor_configuration` exactly as the boot scan does —
  including first-absent replacement when the table is full — and
  persists via the `kSensorNames` field when changed. The page then
  renders the merged mappings classified against that same scan, so
  every detected sensor has a row.
- The rejected-`POST /config` re-render also performs a fresh scan
  for statuses/temperatures, but classifies the submitted candidate
  as-is: no merge and no persistence, so submitted values and NVS
  are untouched, as today. A sensor first seen by that scan simply
  gets its row on the next `GET /`.
- The old `No sensors have been discovered yet.` empty state is
  removed: zero mappings now render three placeholder rows.
- The scan blocks the HTTP handler for the bus conversion duration.
  This is acceptable in Configure mode: the server handles one
  request at a time, and nothing else uses the 1-Wire bus there.
- Out of scope: blocking or warning on save, a Rescan button,
  auto-refresh/polling, JavaScript changes, any change to the
  boot scan, and the internal chip temperature sensor (only
  external DS18B20s count towards the max of 3).

## Buckets

Implementation follows `.opencode/skills/plan_execution/SKILL.md`:
work one bucket at a time, tick it off, record deviations, commit,
and stop for review.

- [x] **Bucket 1 — Sensor detection classification (pure logic).**
  In `components/logic/liblogic/include/logic/sensor_configuration.hpp`
  and `components/logic/liblogic/src/sensor_configuration.cpp`:
  - Add an enum (suggested name `SensorDetection`) with values for
    detected-readable, detected-unreadable, and not-detected.
  - Add a function (suggested name `sensor_detection`) taking an
    `OnewireDeviceId const&` and `Ds18b20Readings const&`, returning:
    - not detected when no reading matches the ID,
    - detected-unreadable when a reading matches but its
      `temperature_` is empty,
    - detected-readable when a reading matches with a temperature.
  - Add a function (suggested name `empty_sensor_slots`) taking
    `SensorNameMappings const&` and returning
    `mappings.capacity() - mappings.size()`.
  - Reuse the existing ID-matching style in that file; do not change
    `update_sensor_configuration` behaviour.
  - Add Unity cases to
    `components/logic/tests/liblogictestcases/test_sensor_configuration.cpp`
    covering all three classifications, an empty scan, and the
    empty-slot count for 0, partial, and full mappings.

  **Done when:** the new cases pass under
  `./scripts/dev.py test-linux unit-tests/unit-tests-linux`, and no
  existing sensor-configuration case changes behaviour.

- [x] **Bucket 2 — Render detection status in the sensor table.**
  In `components/logic/liblogic/include/logic/web/configuration_page.hpp`
  and `components/logic/liblogic/src/web/configuration_page.cpp`:
  - Extend `render_form` with an
    `espidfcpp::Ds18b20Readings const& readings` parameter (update
    every call site, including the tests; pass an empty
    `Ds18b20Readings{}` where a case does not exercise status).
  - In `append_sensor_name_mappings_section`, render a four-column
    table (ROM ID, Name, Status, Temperature):
    - Known rows keep today's escaped ROM ID `<code>` cell and
      `sensor_name_<ROMID>` input; Status uses the exact texts and
      icons from the Decisions section; Temperature shows
      `format_temp_c_x100(temperature_.raw())` + ` °C` when readable,
      else `—`.
    - Append `empty_sensor_slots(mappings)` placeholder rows with
      the exact cells from the Decisions section and no input.
    - Remove the `No sensors have been discovered yet.` branch.
  - Escape user-derived values as today (ROM ID, name); statuses and
    formatted temperatures are generated text.
  - Update `test_configuration_page.cpp`: replace the old empty-state
    case, and add cases asserting each of the four status texts, a
    formatted temperature for a readable sensor, `—` otherwise,
    placeholder rows filling the table to 3, and that the
    three-maximum-length-names case still fits the page capacity.

  **Done when:** the logic host suite passes, including the updated
  page-capacity and name-editing cases, and a mapping that is absent
  from the supplied readings renders `✗ Not detected` with its name
  input unchanged.

- [x] **Bucket 3 — Fresh scan on page load (web wiring).**
  In `components/logic/liblogic/include/logic/web/configuration_web.hpp`,
  `components/logic/liblogic/src/web/configuration_web.cpp`, and
  `components/logic/liblogic/src/application.cpp`:
  - Add an `espidfcpp::Ds18b20&` constructor parameter to
    `ConfigurationWeb` (stored as a member, with a lifetime note in
    the header comment: the `Board` outlives the web object in
    Configure mode), and pass `board_.sensors()` at the construction
    site in `configure_state()`.
  - Add a private scan helper used by `form_handler`: after the
    existing method/URI guards, call `sensors_.read()`, merge via
    `update_sensor_configuration(data_.sensor_name_mappings_,
    readings)`, persist with
    `write_configuration_fields(data_, {ConfigurationField::kSensorNames})`
    when changed, then `render_form(data_, ConfigurationErrors{},
    readings, ctx.body)`.
  - In `submit_handler`'s rejected path only, call `sensors_.read()`
    and pass the result to `render_form(submission.candidate,
    submission.errors, readings, ctx.body)` without merging or
    writing anything.
  - Leave the boot scan in `Application` and all routes, the script,
    and save/reboot behaviour otherwise unchanged.

  **Done when:** the firmware builds for ESP32-S3 and the linux
  simulator app builds (`test-linux` stays green); on the simulator
  or hardware in Configure mode, unplugging a sensor and refreshing
  the page shows `✗ Not detected` without a reboot, replugging shows
  `✓ Detected` with a temperature, and a newly plugged sensor
  appears with an editable name row.

- [x] **Bucket 4 — Quality gates.**
  - Run the quality gates via `./scripts/dev.py` per the
    `quality_checks` skill (formatting, host suites, firmware build)
    and fix what they report.
  - Confirm by inspection that placeholder rows post nothing (no
    named input) and that a save with a `✗ Not detected` row behaves
    exactly as a save today.

  **Done when:** all gates pass with no new warnings in repository
  code, and the manual checks in Bucket 3 are recorded as done.

## Deviations

- Bucket 2: the two `render_form` call sites in
  `components/logic/liblogic/src/web/configuration_web.cpp` were
  updated to pass an empty `Ds18b20Readings{}` in this bucket,
  because that file compiles into `liblogic` on both targets and
  the tree must build between buckets. Bucket 3 replaces both
  with the fresh scan as planned. No other Bucket 3 work moved.
