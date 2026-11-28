# The ESP-IDF C++ wrappers

`components/espidfcpp/` holds `libespidfcpp` and its host and on-target
test projects. Root guidance is in `../AGENTS.md`; layering rules are in
the `platform_layers` skill.

## Layout

- `libespidfcpp/` — the component: public headers in
  `libespidfcpp/include/espidf_cpp/`, sources in `libespidfcpp/src/`.
- `tests/test-espidf-cpp-lib/` — target-neutral Unity cases, linked
  WHOLE_ARCHIVE by both executables so a case is written once.
- `tests/test-espidf-cpp-linux/` — the host executor, for cases that need
  POSIX sockets or the recording `esp_timer` fake.
- `tests/test-espidf-cpp-esp32/` — the ESP32-S3 executor with its `test.py`
  serial driver and sentinel.

Read the headers in `libespidfcpp/include/espidf_cpp/` for the API; no
wrapper inventory is kept here.

## Rules

- Includes always use the `espidf_cpp/` prefix; consumers never name the
  component directory.
- New `.cpp` files must be added to `SRCS` in
  `libespidfcpp/CMakeLists.txt`.
- The fixed-capacity containers live in the lower `libutility` layer,
  not here; the wrappers use them from `utility/`. See
  `../utility/AGENTS.md`.
- Host and chip executables run identical shared case code; only the
  driver beneath the GPIO ISR cases differs (`hal_stub`'s software model
  versus the real driver).

## Tests

Run the host suite with
`./scripts/dev.py test-linux components/espidfcpp/tests/test-espidf-cpp-linux`.
Build the chip suite with
`./scripts/dev.py build-test-espidf-cpp-esp32`, then flash and run it with
`./scripts/dev.py test-esp32 components/espidfcpp/tests/test-espidf-cpp-esp32`.
