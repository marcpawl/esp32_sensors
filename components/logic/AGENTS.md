# The application logic

`components/logic/` holds `liblogic` and its host test project. Root
guidance is in `../AGENTS.md`; layering rules are in the `platform_layers`
skill.

## Layout

- `liblogic/` — the component: public headers in `liblogic/include/logic/`,
  sources in `liblogic/src/`.
- `tests/test-logic/` — a standalone `linux` Unity suite. It builds the
  component's sources and the driver-free firmware sources under
  `mcgowan/src` (`app_config.cpp`, `config_page.cpp`, `power_source.cpp`)
  so the tests exercise real code rather than copies.

Read the headers in `liblogic/include/logic/` for the vocabulary and
functions; no API inventory is kept here.

## Rules

- `liblogic` requires only lower layers: `libespidfcpp`, `hal_common`, and
  `sml` (the state machines). It must **never** require `hal_board` or
  `hal_stub`: board-facing code is templated on `hal_common` concepts and
  each project links exactly one implementation via `EXCLUDE_COMPONENTS`.
- Several headers are deliberately dependency-free (only `<cstdint>` /
  `<cstddef>`, plus `utility::static_string` for `TempText`), and
  `logic/limits.hpp` depends only on `hal_common`'s sensor vocabulary.
  Firmware, tests, and mode selection can therefore use the operating
  modes, capacities, and temperature sentinel without pulling in a board.
- Storage is firmware-only: the `RTC_DATA_ATTR` block and wake-cause
  policy live in `mcgowan/src/rtc_storage.{hpp,cpp}` because
  `RTC_DATA_ATTR` fails to compile on `linux` and the sleep API is
  unlinkable there. The retained block's shape and buffer operations
  live here.
- New `.cpp` files must be added to `SRCS` in `liblogic/CMakeLists.txt`;
  consumers already name the component and need no change.
- Keep chip-specific ESP-IDF calls behind these pure sources: the `linux`
  suite compiles them directly.

## Tests

Run the suite with
`./scripts/dev.py test-linux components/logic/tests/test-logic`.
