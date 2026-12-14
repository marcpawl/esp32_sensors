# Generate every CLion IDE config from metadata

**Goal.** `.idea/cmake.xml` and `.idea/runConfigurations/*.xml` stop being
tracked. `scripts/dev.py clion-run-configs` becomes their only source, deriving
CMake profiles and run configurations from `CMakeLists.txt`, project discovery,
and a small command-metadata table. A fresh clone runs one command to get a
complete CLion setup, and CLion rewriting or reordering these files never shows
up as git churn again.

**Core decision.** Everything under `.idea/` that CLion rewrites is generated
output, not source: 6 CMake profiles, 31 run configurations (15 shell-script,
6 native CMake build, 5 Linux run/test, 5 Linux debug), and the existing
`.iml`. The command always rewrites the
whole set from scratch, prints one summary line, and prunes stale
`*__container*.xml` files. The long explanatory header in `cmake.xml` moves to
`doc/CLion.md`; the generated file keeps a short banner.

## Background

- `cmd_clion_run_configs` (in `scripts/dev.py`) already generates the 5 Linux
  ELF run configs, `.idea/esp32_sensors.iml`, and the linux profiles inside an
  *existing* `.idea/cmake.xml`. It has no code to create `cmake.xml` and
  returns 1 when the file is missing.
- The other 14 run configs are hand-written, yet every one claims "Generated
  from scripts/dev.py" in its comment. Nothing generates them.
- The tracked `cmake.xml` has drifted from its own header: the header says
  every profile has `BUILD_OPTIONS="-j 1"` and lists 5 subprojects, while the
  file has no `BUILD_OPTIONS` and 6 profiles (`esp-idf-stability` was added
  without touching the comment). Generated output wins; the drift goes away.
- `doc/CLion.md` says the Flash config runs `flash mcgowan`; the tracked XML
  runs bare `flash`, which searches from `$PROJECT_DIR$` and currently works
  only because one ESP32 ELF is built.
- Tests currently read the working tree: `ClionExclusionTests` parses
  `.idea/cmake.xml`, `_cmake_run_configurations()` parses
  `.idea/runConfigurations`, and `IdeConfigurationTests` parses
  `Debug_server__container_.xml`. Once the files are untracked these fail on a
  fresh clone, so the tests must parse generator output.
- `.gitignore` deliberately lists each `.idea` file in TRACKED or
  EXPLICITLY IGNORED buckets; both buckets need edits.
- `doc/CLion.md`, `.opencode/skills/clion/SKILL.md`, and a comment in
  `scripts/clion_manual_test.py` describe the current tracked/generated split
  and the old names; they must be rewritten.

## Generated inventory

Profiles (6): one firmware profile plus one per discovered `linux` project
minus privileged ones. Every profile gains `BUILD_OPTIONS="-j 1"`.

Run configurations (31 files), all named `verb: subject`:

| Name | Kind | Payload | Derived from |
|---|---|---|---|
| `build: all` | shell | `python3 scripts/dev.py build` | root aggregator exists |
| `build: hal` | shell | `python3 scripts/dev.py build components/hal` | `components/hal` has a project |
| `build: logic` | shell | `python3 scripts/dev.py build components/logic` | likewise |
| `build: simulator` | shell | `python3 scripts/dev.py build components/simulator` | likewise |
| `build: utility` | shell | `python3 scripts/dev.py build components/utility` | likewise |
| `build: espidfcpp` | shell | `python3 scripts/dev.py build components/espidfcpp` | likewise |
| `flash: mcgowan` | shell | `python3 scripts/dev.py flash mcgowan` | on-target project |
| `flash: test-esp_timer-board` | shell | `python3 scripts/dev.py flash components/hal/tests/esp_timer/board` | on-target project |
| `flash: unit-tests-esp32` | shell | `python3 scripts/dev.py flash unit-tests/unit-tests-esp32` | on-target project |
| `debug: mcgowan` | shell | `python3 scripts/dev.py debug --server mcgowan` | on-target project |
| `debug: test-esp_timer-board` | shell | `python3 scripts/dev.py debug --server components/hal/tests/esp_timer/board` | on-target project |
| `debug: unit-tests-esp32` | shell | `python3 scripts/dev.py debug --server unit-tests/unit-tests-esp32` | on-target project |
| `shell` | shell | `python3 scripts/dev.py shell` | command metadata |
| `test-linux` | shell | `python3 scripts/dev.py test-linux` | command metadata |
| `format-check` | shell | `python3 scripts/dev.py format-check` | command metadata |
| `build: mcgowan` | CMake | profile `Espressif ESP32-S3`, target `mcgowan_build`, no run path | firmware project |
| `build: donny` | CMake | profile `Linux app (donny)`, target `donny_build`, no run path | linux descriptor |
| `build: test-hal-stub` | CMake | matching profile and `_build` target, no run path | linux descriptor |
| `build: test-esp_timer-stub` | CMake | likewise | linux descriptor |
| `build: esp-idf-stability` | CMake | likewise | linux descriptor |
| `build: unit-tests-linux` | CMake | likewise | linux descriptor |
| `run: donny` | Linux ELF | ELF config with run path and before-launch build | linux descriptor |
| `test: test-hal-stub` | Linux ELF | existing ELF config | linux descriptor |
| `test: test-esp_timer-stub` | Linux ELF | existing ELF config | linux descriptor |
| `test: esp-idf-stability` | Linux ELF | existing ELF config | linux descriptor |
| `test: unit-tests-linux` | Linux ELF | existing ELF config | linux descriptor |
| `debug: donny` | Linux ELF | same body as `run: donny`, for the Debug button | linux descriptor |
| `debug: test-hal-stub` | Linux ELF | same body as its `test:` config | linux descriptor |
| `debug: test-esp_timer-stub` | Linux ELF | likewise | linux descriptor |
| `debug: esp-idf-stability` | Linux ELF | likewise | linux descriptor |
| `debug: unit-tests-linux` | Linux ELF | likewise | linux descriptor |

The Linux `build:` configs are native CMake configurations that only build the
root aggregate target. The `run:`/`test:` and `debug:` pairs carry identical
bodies (run path plus before-launch build); CLion launches either under Run or
Debug, so the separate `debug:` entries exist purely to make debugging
discoverable in the dropdown. The on-target `debug:` entries are different:
they start the OpenOCD debug server via `dev.py debug --server`, they do not
attach a host debugger.

Deliberately gone:

- `Linux_app__donny__container_CMake_.xml` — duplicates `run: donny`, which
  carries the before-launch build and the ELF path.
- `menuconfig: …` — no menuconfig run configuration at all; use a terminal or
  the `shell` config.
- `Build_firmware` is replaced by `build: all`, matching what it actually ran.
- `Build <component> component`'s five buttons keep their behaviour under
  `build: <component>` names.

`components/hwconfig` and `components/sml` introduce no `build:` config because
no ESP-IDF project lives under them; a new test project under a component adds
that component's build button automatically.

## Derivation rules

- **On-target projects**: `_discover_projects(root)` filtered to targets other
  than `linux` (today `esp32s3`), in path order. Each yields `flash:` and
  `debug:` configs; the directory argument is the repo-relative project path.
- **Per-component builds**: top-level directories under `components/` that
  contain at least one discovered project, in name order. The argument is the
  repo-relative component directory.
- **Firmware**: emitted only if `FIRMWARE_DIR` is a discovered project. Yields
  `build: mcgowan` (native CMake, profile `Espressif ESP32-S3`, target
  `mcgowan_build`) and `debug: mcgowan` (shell, OpenOCD server).
- **Linux executables**: unchanged descriptor derivation
  (`_clion_linux_descriptors`). Each yields three configs: `build: <name>`
  (native CMake, `_build` target, no run path), `run: donny` / `test: <name>`
  (ELF body), and `debug: <name>` (same ELF body as its run/test config).
- **Generic workflow configs**: a tiny table in `dev.py` mapping the three
  commands (`shell`, `test-linux`, `format-check`) to their invocations, plus
  `build: all`. These are not CMake metadata and keep the table honest.

## Rendering

`_render_clion_shell_configuration(name, script)` emits the current
`ShConfigurationType` shape, unchanged: `SCRIPT_TEXT`,
`INDEPENDENT_SCRIPT_PATH=true`, empty `SCRIPT_PATH`/`SCRIPT_OPTIONS`,
`SCRIPT_WORKING_DIRECTORY=$PROJECT_DIR$`, `INTERPRETER_PATH=/bin/bash`,
`EXECUTE_IN_TERMINAL=true`, `EXECUTE_SCRIPT_FILE=false`, `<method v="2" />`.

`_render_clion_cmake_run_configuration(name, profile, target, run_path=None)`
emits the current `CMakeRunConfiguration` shape with `PROJECT_NAME` from the
root `project()`, `CONFIG_NAME`, `TARGET_NAME`, the
`CidrBuildBeforeRunTaskProvider$BuildBeforeRunTask` before-launch task, and
`RUN_PATH` only when a run path is passed. `build:` configs pass no run path;
`run:`/`test:`/`debug:` configs pass the ELF path.

`_clion_run_config_filename(name)` reproduces CLion's file naming: `&` becomes
`and`, every other character outside `[A-Za-z0-9_-]` becomes `_`, then
`__container_.xml` is appended. Example: `build: all` →
`build__all__container_.xml`; `flash: mcgowan` →
`flash__mcgowan__container_.xml`; `test: test-hal-stub` →
`test__test-hal-stub__container_.xml`.

`_render_clion_cmake_xml(descriptors)` replaces `_update_clion_cmake_xml` and
builds the file from scratch:

- XML declaration;
- a short banner: generated by `scripts/dev.py clion-run-configs`, do not edit,
  see `doc/CLion.md`;
- `<project version="4">` / `CMakeSharedSettings` / `<configurations>` with the
  firmware profile first, then linux profiles, each carrying
  `BUILD_OPTIONS="-j 1"`;
- trailing newline.

No part of the long header is preserved; its content moves to `doc/CLion.md`.

## Command behaviour

1. Discover descriptors, components, and on-target projects.
2. Build the full `{filename: content}` map in memory.
3. `mkdir -p .idea/runConfigurations`.
4. Delete existing `*__container*.xml` files not in the map. The glob covers
   the new `__container_.xml` names and the legacy `__container.xml` /
   `__container_CMake_.xml` names. Files that do not match are left alone.
   Caveat: a developer's personal config whose name ends in `__container_` is
   also deleted; that is accepted as the cost of pattern pruning.
5. Write every file, overwriting silently.
6. Render `cmake.xml` from scratch and write it, creating `.idea` if needed.
7. Compute exclusions from the rendered XML and write the module.
8. Print one summary line: profiles written, run configs written, stale files
   removed, module exclusions. No per-file warnings.

The command no longer fails when `cmake.xml` is missing, and it does not touch
anything outside `.idea/`.

## Tracked versus local

- Removed from the index: `.idea/cmake.xml` and every
  `.idea/runConfigurations/*.xml`.
- `.gitignore`: move `.idea/cmake.xml` to the EXPLICITLY IGNORED bucket and add
  `.idea/runConfigurations/` there, with a comment naming
  `scripts/dev.py clion-run-configs`. Update the bucket prose; do not ignore
  the whole `.idea/`.
- `.idea/modules.xml`, `misc.xml`, `vcs.xml`, `editor.xml`, `.name`, the
  `codeStyles/`, and `.idea/.gitignore` stay tracked.
- No auto-generation on other commands. `doc/CLion.md` and the CLion skill say
  to run `dev.py clion-run-configs` after cloning and after adding or removing
  a subproject (`AGENTS.md` has no `.idea` references to update).
  `clion-build` keeps regenerating at the
  end; `clion-manual-test` already runs it as part of its sequence.

## Buckets

- [x] **Bucket 1 — Generate profiles and run configurations in `dev.py`.**
  - Add the short banner constant and `_render_clion_cmake_xml`; delete
    `_update_clion_cmake_xml` and its header-preservation regex.
  - Add `BUILD_OPTIONS="-j 1"` to the firmware profile constant and to
    `_render_clion_cmake_profiles`.
  - Add `_clion_subproject_ids(root)` (generalize the existing linux-only
    regex to both build dirs), `_clion_on_target_descriptors(root)`, and
    `_clion_buildable_components(root)`.
  - Add render helpers for shell and CMake run configurations (`run_path`
    optional), the filename helper, and the command-metadata table for
    `build: all`, `shell`, `test-linux`, `format-check`.
  - Give `_render_linux_run_configuration` the new `run:`/`test:` names and
    route it through the filename helper; render `build:` and `debug:` siblings
    from the same descriptor (debug reuses the ELF body, build drops it).
  - Emit `build: mcgowan` from the firmware profile and `debug: mcgowan` from
    the on-target set.
  - Rewrite `cmd_clion_run_configs` to build the whole map, prune
    `*__container*.xml` not wanted, write, render `cmake.xml` from scratch,
    then write the module and print the summary.
  - Update the constants' comments (`CLION_RUN_CONFIG_DIR`,
    `CLION_MODULE_FILE`) to say all three artifacts are generated.
  - Done when a temp root with `CMakeLists.txt`, `components/`, `unit-tests/`,
    and `mcgowan/` but no `.idea/cmake.xml` produces 6 profiles, 31 run
    configs, and the module, and a second run is byte-identical.

- [x] **Bucket 2 — Untrack and ignore the generated files.**
  - `git rm .idea/cmake.xml .idea/runConfigurations/*.xml`.
  - Update the `.gitignore` TRACKED/IGNORED comment block and rules: move
    `.idea/cmake.xml`, add `.idea/runConfigurations/`.
  - Run `./scripts/dev.py clion-run-configs` and confirm the regenerated files
    match the generator and `git status` shows only intended tracked changes.
  - Done when a clean clone plus that one command yields the full `.idea`
    setup, and `git status` stays clean after CLion rewrites the files.

- [x] **Bucket 3 — Validate generators instead of the working tree.**
  - Rewrite `ClionExclusionTests` to build `cmake.xml` via
    `_render_clion_cmake_xml(dev._clion_linux_descriptors(dev.REPO_ROOT))` and
    parse that; assert it still excludes every generation directory and the
    fixed trees.
  - Replace `test_update_cmake_xml_preserves_header_and_replaces_profiles` with
    a render test: banner present, firmware profile first, every linux profile,
    `BUILD_OPTIONS="-j 1"`, no old-format elements.
  - Serve `_cmake_run_configurations()` from the generated config map; assert
    six native build configs (firmware plus five linux), each profile exists,
    each `TARGET_NAME` is the matching `_build` target, and only the ELF ones
    carry a `RUN_PATH`.
  - Rewrite `IdeConfigurationTests`'s CLion case against the generated
    `debug: mcgowan` payload.
  - Extend `ClionRunConfigTests`: 31 expected filenames, no `menuconfig`
    config, no donny CMake config, per-target flash/debug arguments, a
    build/run/debug trio per linux executable, stale `*__container*.xml`
    pruned while an unrelated `notes.xml` survives, missing-`cmake.xml`
    success, and idempotent second run.
  - Done when self-check passes with `.idea/cmake.xml` and
    `.idea/runConfigurations/` temporarily moved aside.

- [x] **Bucket 4 — Move the explanation and update docs.**
  - `doc/CLion.md`: absorb the `cmake.xml` header content (file format, one
    profile per executable, build directories, coexisting resolve configs,
    toolchain and `-j 1`, known limitation, regeneration triggers), list the
    new run-config names, drop the menuconfig button, describe per-project
    flash/debug, and keep the "run clion-run-configs after clone" step.
  - `.opencode/skills/clion/SKILL.md`: replace the run-config table and the
    shared/local file lists; delete stale claims (eleven script configs, four
    CMake configs, tracked `cmake.xml`, menuconfig button).
  - Update the `clion-run-configs` comment in `scripts/clion_manual_test.py`
    and the `dev.py` usage/header comments that call the run configs "shared".
  - Done when no doc claims a generated `.idea` file is tracked and no doc
    names a removed run configuration.

## Risks

- CLion may rewrite attribute order or indentation after the generator writes.
  That is now expected and harmless: files are ignored, and the next run
  restores canonical bytes.
- Pattern pruning can remove a personally created config whose name ends in
  `__container_`; the plan accepts this and documents it.
- `dev.py clion-run-configs` no longer validates that a hand-maintained
  `cmake.xml` is well formed, because there is no hand-maintained file. A
  malformed generated file would be a generator bug caught by Bucket 3.
- The `debug:` configs for Linux executables have the same body as their
  `run:`/`test:` siblings; CLion can already Debug those. The duplication is
  intentional discoverability, at the cost of five extra near-identical files.
- The `debug:` configs for on-target test projects assume a connected board and
  JTAG; they are cheap to keep and mirror the flash set, but may be unused in
  practice.

## Done when

- Fresh clone, `./scripts/dev.py clion-run-configs`, open CLion: 6 CMake
  profiles and 31 run configurations are present with the names above, and the
  generated `.iml` exclusions are intact.
- No generated `.idea` file appears in `git status`, before or after CLion
  touches it.
- self-check passes without `.idea/cmake.xml` or `.idea/runConfigurations/` on
  disk.
- `doc/CLion.md` explains the CMake profile format and the regeneration rule,
  and no doc or skill references a removed config.

## Deviations

- **Bucket 1 — component build configs.** `_clion_buildable_components`
  follows the strict derivation rule: only components with a discovered
  ESP-IDF project get a `build:` config. `components/logic` and
  `components/utility` hold library/test CMakeLists consumed by
  `unit-tests-linux`, not ESP-IDF projects, so today they yield only
  `build: hal`, `build: simulator`, and `build: espidfcpp` (the old logic and
  utility buttons ran `build components/<name>`, which climbed to the repo
  root and built everything). Confirmed with the user.
- **Bucket 1 — on-target run configs.** Every discovered non-`linux` project
  gets `flash:`/`debug:` configs, including
  `components/espidfcpp/tests/wifi_ap_death` (not in the root aggregator).
  Confirmed with the user; the subject falls back to the CMake project name
  when the root aggregator does not list the project. The total stays 31 run
  configurations (three component builds plus four on-target pairs).
- **Bucket 1 — test compatibility.** The existing `ClionRunConfigTests` were
  updated just enough to keep `self-check` green after the helper renames,
  the root `project()` requirement, and the new config names; the full test
  rewrite stays in Bucket 3.
- **Bucket 4 — `dev.py clean` preserves the generated `.idea` files.** Once
  `cmake.xml` and `runConfigurations/` became git-ignored, `git clean -fdX`
  would have deleted them along with the module, contradicting the
  `cmd_clean` docstring and the `CLEAN_EXCLUDES` comment. Added the three
  paths to `CLEAN_EXCLUDES` (with test updates) so `clean` keeps the
  generated IDE setup, and updated the `scripts/AGENTS.md` `clion-*`
  descriptions that still described only the linux ELF configs.
