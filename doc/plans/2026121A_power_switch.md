Goal: Replace the faulty two-pole DPST Config-Off-Run selector with two
independent on-off switches: a power switch that removes power from the ESP
board, and a single mode switch on `GPIO_NUM_1` where ON means Config and OFF
means Run, eliminating the wiring that powered both sense pins. In the
simulator, `scripts/donny.py` must retain the power and mode-switch state and
restore it when `donny` starts; switch state must never be stored in NVS.

Core decision: Delete the second sense pole and the `Off`/`Invalid` semantics
from the firmware and simulator vocabulary: remove `Mode::kOff`,
`Mode::kInvalid`, `switch_run`, and all switch NVS keys/restore logic; reduce
`mode_from_switches` to the single mode switch mapping and leave `GPIO_NUM_2`
unused.

## Buckets

Implementation follows `.opencode/skills/plan_execution/SKILL.md`. Stop for
review after each bucket.

- [x] 1. Reduce `liblogic` to one mode switch
  - Delete `kOff` and `kInvalid` from `logic::Mode`; keep the existing values
    for `kConfigure` and `kRun`. `to_string()` names only those two modes.
  - Change `thermo::logic::mode_from_switches` to take one `SwitchState`:
    `kOn` selects `Mode::kConfigure`, `kOff` selects `Mode::kRun`. Keep the
    function name and its pure, `constexpr`, dependency-free contract.
  - In `Application`, read only `board_.switch_config()` in `update_mode()`.
    Initialize `mode_` to a valid value (`Mode::kRun`). Remove `off_state()`
    and the `Off`/`Invalid` cases from `application_main()`.
  - Update comments in `mode.hpp`, `mode_selection.hpp`, `application.hpp`,
    and `application.cpp` so they describe one mode switch and two modes.
  - Rewrite `components/logic/tests/liblogictestcases/test_mode_selection.cpp`
    for the two states, including the `constexpr` assertions and `to_string()`
    checks. Remove its DPDT, centre, and both-on cases.
  - Definition of done: `./scripts/dev.py build unit-tests/unit-tests-linux
    mcgowan` and `./scripts/dev.py test-linux unit-tests/unit-tests-linux`
    pass. No live code references `Mode::kOff` or `Mode::kInvalid`.

- [ ] 2. Remove switch persistence from NVS and restore state in Python
  - Delete `components/simulator/libsimulator/include/simulator/
    restore_hardware.hpp`, `src/restore_hardware.cpp`, and
    `tests/libsimulatortestcases/test_restore_hardware.cpp`.
  - Remove those source/header entries from the `libsimulator` and
    `libsimulatortestcases` `CMakeLists.txt` files.
  - In `components/simulator/exe/donny/main/main.cpp`, remove the
    `restore_hardware()` include and call. Keep `install_persistent_flash()`
    and update its comment: NVS is still needed for configuration data, but
    no longer stores switch state.
  - In `components/simulator/libsimulator/src/console_apply.cpp`, remove the
    NVS include, the namespace/key constants usage, and both switch writes.
    Keep applying and logging `switch_config`; leave `switch_run` support in
    place until bucket 3.
  - In `scripts/donny.py`, remove `run` from the `switch` and `no switch`
    parser choices, completions, help text, `render_model()` field order, and
    `_preserved_state()`. Retain `power` and `switch_config` in the preserved
    state so the existing `_spawn(preserved)` restart path restores them.
  - Update `scripts/test_donny.py`: remove `switch_run` from commands, sent
    documents, model payloads, rendering, and send tests; add assertions that
    a restart sends `power` and `switch_config` first.
  - Definition of done: `./scripts/dev.py build unit-tests/unit-tests-linux
    components/simulator/exe/donny`, `./scripts/dev.py test-linux
    unit-tests/unit-tests-linux`, `./scripts/dev.py self-check`, and
    `./scripts/dev.py pycodestyle` pass. No live code writes switch state to
    NVS or mentions `restore_hardware`.

- [ ] 3. Remove the run sense pole from hardware and console
  - Remove `kSwitchRun` from `components/hwconfig/include/hwconfig/
    hwconfig.hpp` and `components/logic/liblogic/include/logic/pin_map.hpp`.
    Leave `GPIO_NUM_2` otherwise unused.
  - In `components/logic/liblogic/include/logic/board.hpp`, remove the
    `switch_run()` accessors, `switch_run_` member, and its constructor
    initializer. Describe `switch_config` as the mode switch: ON is Config,
    OFF is Run.
  - In `simulator/BoardSimulator`, remove `soft_switch_run` and its
    initializer. Update comments that refer to two mode-sense poles.
  - Remove `run` from `console_protocol_detail.hpp` `SwitchFields`, the
    `switch_run` branch in `console_parse.cpp`, its application/log in
    `console_apply.cpp`, and its output in `console_render.cpp`. Emit only
    `switch_config` in the switch section, with no trailing comma.
  - Update `components/simulator/tests/libsimulatortestcases/
    test_console_protocol.cpp` expected documents and inputs: remove every
    `switch_run` field and run-specific case; keep Config coverage for
    `switch_config`.
  - Update the mode-sense comment in `components/espidfcpp/libespidfcpp/
    src/switch.cpp`: GPIO 1 high is Config, GPIO 1 low is Run.
  - Definition of done: `./scripts/dev.py build unit-tests/unit-tests-linux
    mcgowan components/simulator/exe/donny` and `./scripts/dev.py test-linux
    unit-tests/unit-tests-linux` pass. No live code uses `switch_run`,
    `soft_switch_run`, `kSwitchRun`, or `sw_run`.

- [ ] 4. Update the board model and documentation
  - In `wokwi/diagram.json`, remove the `sw_run` part, its two connections,
    and the stale RUN text part. Keep one slide switch on `GPIO_NUM_1` and
    label its ON position Config and its OFF position Run.
  - In `wokwi/Wokwi.md`, replace the two-switch table and three-position mode
    table with one mode switch: ON is Configure, OFF is Run. State that the
    separate power switch is external to the Wokwi GPIO model and is driven
    by the simulator console `power` field.
  - In `doc/Specification.md`, update the introduction, section 2.2, and
    section 3 headings 3.1-3.3. Keep the section numbers: 3.1 describes the
    power switch being off with no firmware running, 3.2 is Config when the
    mode switch is on, and 3.3 is Run when it is off. Remove the centre/off,
    delay, and reboot text.
  - Update `.opencode/commands/review.md` to review Configure/Run modes and
    the power switch instead of Configure/Off/Run.
  - Update `components/simulator/AGENTS.md` and
    `components/simulator/tests/AGENTS.md`: remove the `restore_hardware()`
    description, explain that `scripts/donny.py` preserves `power` and
    `switch_config`, and describe the one-switch console protocol.
  - Definition of done: Markdown prose stays under 80 columns;
    `python -m json.tool wokwi/diagram.json` succeeds; no live documentation
    outside `doc/plans/` describes a DPDT selector, `Mode::kOff`,
    `Mode::kInvalid`, `switch_run`, or GPIO 2 as a mode sense input.

- [ ] 5. Verify the finished change
  - Search the live tree for `Mode::kOff`, `Mode::kInvalid`, `switch_run`,
    `sw_run`, `kSwitchRun`, `kRunSwitchKey`, and `restore_hardware`. Ignore
    `doc/plans/`, `doc/plans/archive/`, and `third_party/`.
  - Run `./scripts/dev.py format` for changed C/C++ sources, then the gates
    in `.opencode/skills/quality_checks/SKILL.md`: `pycodestyle`,
    `format-check`, `build`, `build --analyzer`, `clang-tidy`, `test-linux`,
    and `self-check`.
  - Definition of done: every gate passes and a reviewer can see that the
    firmware has exactly two modes, one mode sense pin, and no switch state
    in NVS.

## Deviations
