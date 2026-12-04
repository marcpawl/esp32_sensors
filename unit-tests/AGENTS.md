# Consolidated unit tests

This layer holds the two consolidated Unity executables, their shared
`ordered_runner.hpp`, and the layer -1 `esp-idf-stability` suite. The case
libraries live in the `lib*testcases` components under `components/*/tests/`,
which own their sources and register the cases. One runner per consolidated
driver calls the shared helper; the libraries are linked WHOLE_ARCHIVE so new
cases need no runner change.

- `unit-tests-linux` builds for `linux` and runs every case library.
- `unit-tests-esp32` builds for ESP32-S3 and runs only chip-safe cases.
  Host-only sources must be excluded by an `IDF_TARGET` guard in their library.
- `esp-idf-stability` pins the `esp_private` ESP-IDF linux flash emulation
  that persistent NVS depends on. It runs before every other suite.

`esp-idf-stability` records the ESP-IDF build it last passed under in
`validated-idf-version.txt`. `dev.py` skips its build and run while the
container's ESP-IDF matches that file. Name the directory explicitly
(`dev.py test-linux unit-tests/esp-idf-stability`) to force it, and update the
file only after the suite passes on a new dev image.

Both drivers select `CONFIG_COMPILER_OPTIMIZATION_NONE=y`, so the runners and
their linked cases build at `-O0` rather than ESP-IDF's `-Og` debug default.

The on-target `test.py` drivers use `scripts/on_target_driver.py` for the
serial loop. A line starting with an ESP-IDF panic prefix (`***ERROR***`,
`Guru Meditation Error`, `abort() was called`, …) fails the run immediately:
the panic handler reboots the chip, and the restarted suite could otherwise
print a pass sentinel that hides the crash.

`ordered_runner.hpp` sorts Unity's registrations by the layer that owns each
case's source file, so the executable order is the platform-layer order even
when link order changes. Add a case to the library belonging to the component
under test and list its source in that library's `SRCS`. `libsimulator` is
host-only, so its library must never be required by the chip driver.
