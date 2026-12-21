# The ESP-IDF C++ wrappers

`components/espidfcpp/` holds `libespidfcpp` and its test-case library. Root
guidance is in `../AGENTS.md`; layering rules are in the `platform_layers`
skill.

## Layout

- `libespidfcpp/` — the component: public headers in
  `libespidfcpp/include/espidfcpp/`, sources in `libespidfcpp/src/`.
- `tests/libespidfcpptestcases/` — Unity cases linked WHOLE_ARCHIVE by both
  consolidated drivers. Chip-safe sources build for both targets; the
  socket-driven HTTP server, timer, and its fake are guarded to `linux`.

Read the headers in `libespidfcpp/include/espidfcpp/` for the API; no
wrapper inventory is kept here.

## Rules

- Includes always use the `espidfcpp/` prefix; consumers never name the
  component directory.
- New `.cpp` files must be added to `SRCS` in
  `libespidfcpp/CMakeLists.txt`.
- Platform-neutral wrappers build for both targets: `ota.cpp` calls the
  ESP-IDF OTA APIs on the chip and uses the `hal_stub` host implementation on
  `linux`.
- The fixed-capacity containers live in the lower `libutility` layer,
  not here; the wrappers use them from `utility/`. See
  `../utility/AGENTS.md`.
- Put a new case in `tests/libespidfcpptestcases/src/` and list it there.
  Guard it with `IDF_TARGET` only when it cannot run on the chip; the GPIO ISR
  cases run on both targets with `hal_stub` supplying the host model.

## Tests

The consolidated drivers run the cases:

- `./scripts/dev.py test-linux unit-tests/unit-tests-linux`
- `./scripts/dev.py build unit-tests/unit-tests-esp32`, then
  `./scripts/dev.py test-esp32 unit-tests/unit-tests-esp32`
