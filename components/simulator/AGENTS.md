# The simulator

`components/simulator/` holds the host-side simulator component, the
`donny` emulated application, and the simulator's test-case library. Root
guidance is in `../AGENTS.md`; layering rules are in the `platform_layers`
skill.

## Layout

- `libsimulator/` — the component. Add `.cpp` files to its `SRCS` and
  public headers to `INCLUDE_DIRS` / `target_sources()`; consumers already
  name the component, so nothing else changes.
- `exe/donny/` — the `linux`-emulated application (`project(donny)`,
  `donny.elf`).
- `exe/wifi_hwsim/` — the opt-in real-radio integration
  (`project(wifi_hwsim)`), built by the root aggregator and run only through
  `dev.py wifi`.
- `tests/libsimulatortestcases/` — host-only Unity cases linked WHOLE_ARCHIVE
  by `unit-tests-linux`.

`libsimulator` targets `linux` only: the firmware never puts
`components/simulator` on its component search path, and the component
fails at configure time for any other `IDF_TARGET`. It requires only
lower layers: `liblogic` is public because `BoardSimulator` derives from
`logic::Board`, `libespidfcpp` private because only the source names
`SoftSwitch` and `Nvs`. `hal_board` cannot link on `linux`: its
`esp_driver_tsens` dependency pulls in a SoC-only Kconfig chain.

`exe/wifi_hwsim` is in the root build but not in `test-linux`. It selects
`THERMO_WIFI_BACKEND=HWSIM` so `libespidfcpp` links `hal_hwsim` instead of the
stub WiFi driver; running it requires the privileged `dev.py wifi` container.

`restore_hardware()` reads the two mode-sense pole positions from NVS and
drives matching `SoftSwitch`es. Call it in `app_main` before the board is
constructed: firmware poles survive a reboot, simulator GPIO levels do
not. The console and the save side share the public namespace and key
constants; values are stored as bool/uint8 0/1. See
`simulator/restore_hardware.hpp`.

## Debugging

`exe/donny/` selects `CONFIG_COMPILER_OPTIMIZATION_NONE=y`, as do both
consolidated test drivers, so those binaries build at `-O0` instead of
ESP-IDF's `-Og` debug default. Debug info stays on, which keeps
source-level stepping predictable.

`app_main` also calls `prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY)`: with the
host's usual `ptrace_scope=1`, Yama otherwise rejects `PTRACE_ATTACH` from
`scripts/donny.py`, which starts `donny.elf` as a sibling of CLion's
debugger. The opt-in stays in this host-only app; other `linux` ELFs must
be launched from CLion or need `ptrace_scope=0`.

## The console protocol

`donny` has no hardware for a test driver to change, so `ConsoleTask` is
that channel: one JSON object per line on stdin, a complete state
snapshot per line on stdout. See
`libsimulator/src/console_protocol_detail.hpp` and its parse/render sources
for the fields and error forms; do not duplicate the field list here.

Non-obvious constraints:

- stdout is the protocol; ESP-IDF logs go to stderr via
  `esp_log_set_vprintf()` installed by static init (inside `app_main` is
  too late — the port logs "Starting scheduler" first).
- stdin is read with `read()`, retrying `EINTR`: the `linux` FreeRTOS port
  drives its scheduler from a 1 kHz `SIGALRM` installed without
  `SA_RESTART`, so `fgets` sees a sticky error and reports false EOF.
- Fields that only report state (`wifi.initialized`, `deep_sleep.last_s`,
  and AP/station config while down) are ignored on input so a read/edit/
  write round trip is byte-identical.
- Exceptions are off (`CONFIG_COMPILER_CXX_EXCEPTIONS=n`), so the protocol
  uses a small scanner and writer in `console_parse.cpp` and
  `console_render.cpp`, never `try`/`catch`. GCC 13's analyzer cannot finish
  analyzing the vendored general-purpose JSON library's parse path on this
  host, so the simulator does not use it.

## Host tests

`tests/libsimulatortestcases/` publicly requires `libsimulator` and
privately requires `libespidfcpp`, `liblogic`, `hal_stub`, and `unity`.
`test_restore_hardware.cpp` writes pole positions through `Nvs`, runs
`restore_hardware()`, and reads the resulting pin levels; the pin numbers
come from `logic/pin_map.hpp`, as the component's do. Add cases in new
sources and list them in `CMakeLists.txt`; `WHOLE_ARCHIVE` keeps
registrations linked.

The chip driver must not add `components/simulator/tests` to its component
search path. Run the cases through
`./scripts/dev.py test-linux unit-tests/unit-tests-linux`.
