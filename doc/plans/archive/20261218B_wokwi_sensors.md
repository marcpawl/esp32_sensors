# Wokwi sensor values and chip-temperature skip

**Goal:** Make the Wokwi nightly suite pass by giving its two DS18B20s fixed
readings (`sensor_1` = 21.5 °C, `sensor_2` = 23.0 °C) and skipping the
internal chip-temperature case only under Wokwi, while keeping its assertion
active on real hardware.

**Core decision:** Detect Wokwi at runtime from an explicit Wokwi-only MAC
address in `wokwi/diagram.json`, using `esp_read_mac` in the test and Unity's
ignore path—not a separate executable or build flag.

## Buckets

Follow `.opencode/skills/plan_execution/SKILL.md` to implement these buckets
one at a time.

- [x] **Bucket 1 — Wokwi diagram values and MAC marker**

  - In `wokwi/diagram.json`:
    - set `sensor_1`'s `attrs.temperature` to `"21.5"`;
    - set `sensor_2`'s `attrs.temperature` to `"23.0"`;
    - add `"macAddress": "02:00:00:00:00:01"` to the `esp` board's `attrs`.
  - In `wokwi/Wokwi.md`:
    - document the DS18B20 readings (21.5 °C and 23.0 °C) in the 1-Wire
      sensors section;
    - document the Wokwi-only locally administered MAC address
      `02:00:00:00:00:01` and that the on-target chip-temperature case uses it
      to identify the simulator.

  **Done when:** `python3 -m json.tool wokwi/diagram.json >/dev/null`
  succeeds and `wokwi/Wokwi.md` matches the diagram.

- [x] **Bucket 2 — Skip chip-temperature test under Wokwi**

  - In `components/espidfcpp/tests/libespidfcpptestcases/CMakeLists.txt`, make
    the test-case library depend on `esp_hw_support` for the MAC API.
  - In
    `components/espidfcpp/tests/libespidfcpptestcases/src/test_chip_temperature_board.cpp`:
    - include the ESP-IDF MAC header with the repository's diagnostic pragmas;
    - read the station MAC with `esp_read_mac` before constructing the
      sensor, assert the call returns `ESP_OK`, and call
      `TEST_IGNORE_MESSAGE(...)` when it matches
      `02:00:00:00:00:01`;
    - otherwise keep the existing init, read, and plausible-temp assertions
      unchanged;
    - explain in comments that Wokwi does not emulate the on-chip temperature
      peripheral, so this MAC marker is the only skip condition.

  **Done when:** `./scripts/dev.py build unit-tests/unit-tests-esp32` succeeds
  and the test still compiles only for the chip target.

- [x] **Bucket 3 — Verification and quality gates**

  - Run the applicable quality checks from `quality_checks` through
    `./scripts/dev.py` for the changed C++/CMake files and fix any findings.
  - Confirm `wokwi/diagram.json` is valid JSON and the host suites still pass.
  - Confirm the Wokwi workflow can be dispatched manually to verify the skip
    (`gh workflow run wokwi.yml --ref v0.1 -f force=true`); a local Wokwi token
    is not required for the code change.

  **Done when:** applicable quality gates pass and the verification steps are
  recorded.

## Deviations

- Bucket 3: the manual Wokwi dispatch got past the chip-temperature skip but
  hit the task watchdog while the logic tests ran (issue #306). Following
  `bug_found`, this task is interrupted on `wokwi` and the fix continues on
  `fix/wokwi-task-watchdog` from base `00bb4c0`; resume after the fix merges.
