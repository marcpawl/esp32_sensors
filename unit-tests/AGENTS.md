# Consolidated unit tests

This layer holds the two Unity executables and their shared
`ordered_runner.hpp`. The cases live in the `lib*testcases` components under
`components/*/tests/`, which own their sources and register the cases. One
runner per driver calls the shared helper; the libraries are linked
WHOLE_ARCHIVE so new cases need no runner change.

- `unit-tests-linux` builds for `linux` and runs every case library.
- `unit-tests-esp32` builds for ESP32-S3 and runs only chip-safe cases.
  Host-only sources must be excluded by an `IDF_TARGET` guard in their library.

Both drivers select `CONFIG_COMPILER_OPTIMIZATION_NONE=y`, so the runners and
their linked cases build at `-O0` rather than ESP-IDF's `-Og` debug default.

`ordered_runner.hpp` sorts Unity's registrations by the layer that owns each
case's source file, so the executable order is the platform-layer order even
when link order changes. Add a case to the library belonging to the component
under test and list its source in that library's `SRCS`. `libsimulator` is
host-only, so its library must never be required by the chip driver.
