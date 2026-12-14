# CLion IDE


## Version

Version: CLion 2026.3

## CLion IDE usage

CLion connects to the container using ssh.

Ensure that you have ssh keys in ~/.ssh.

### Generate the IDE configuration

`./scripts/dev.py clion-run-configs` writes every CLion file the IDE would
otherwise rewrite:

- `.idea/cmake.xml` — the CMake profiles;
- `.idea/runConfigurations/*__container_.xml` — the run configurations;
- `.idea/esp32_sensors.iml` — the module with analysis exclusions.

All three are git-ignored and rewritten from scratch on every run, so CLion
reordering or editing them never shows up as a git change. Nothing else
under `.idea/` is touched. Run the command after cloning and after adding,
removing, or renaming a subproject; `clion-build` runs it at the end of a
full build.

The generated module excludes these directories from analysis:

- every generated build tree;
- the `.clion/` compilation-database project;
- `doc/`, `docker/`, and `third_party/`.

### Prepare compile database
On the host prepare the container by having a clean build,
with the compile commands database built.

```console
$ ./scripts/dev.py up
$ ./scripts/dev.py build
$ ./scripts/dev.py clion-compdb
$ ./scripts/dev.py clion-run-configs
```

#### CMake profile format

`cmake.xml` stores the profiles through `CMakeSharedSettingsStorage`, whose
XML state is the element children of
`<component name="CMakeSharedSettings">`. Each `<configuration>` element
understands only these attributes:

- `PROFILE_NAME`
- `ENABLED`
- `CONFIG_NAME`
- `TOOLCHAIN_NAME`
- `GENERATION_DIR`
- `BUILD_OPTIONS`
- `GENERATION_OPTIONS`
- `GENERATION_PASS_SYSTEM_ENVIRONMENT`
- `ADDITIONAL_GENERATION_ENVIRONMENT`
- `NO_GENERATOR`
- `FROM_PRESET`

Do not use the pre-2023 shape (`<option name="configurations"><list>` with
`BUILD_DIR`, `CMAKE_OPTIONS`, or `GENERATOR_NAME`): the current loader finds
no `configurations` child there, so the project ends up with zero profiles
and every CMake run configuration fails with "cannot find any profile". The
generated file always uses the shape above.

#### One profile per executable

The repository root is not an ESP-IDF project: its `CMakeLists.txt` is a
plain aggregator, `project(... NONE)`, that only defines custom targets
which shell out to `idf.py`. Each subproject is a standalone ESP-IDF
project, so it gets its own profile:

- `Espressif ESP32-S3` — the firmware in `mcgowan/`;
- `Linux app (donny)` — the simulated application;
- `Host tests (<subproject>)` — one per other host suite.

#### Build directories

Each profile keeps its own `cmake-build-*` tree so CLion never shares a
CMake cache with the canonical `idf.py` trees that `scripts/dev.py` writes
(for example `mcgowan/build_esp32s3` or
`unit-tests/unit-tests-linux/build_linux`). Sharing a directory does not
work: `idf.py` and CLion overwrite each other's CMake cache and Ninja
state. All `cmake-build-*` directories are git-ignored.

#### Coexisting resolve configurations

The projects share sources — `mcgowan/src` is compiled by several host
suites, and `components/*` by all of them — while the firmware (Xtensa,
esp32s3) and the host suites (linux) need different defines and include
paths, notably the chip-only ESP-IDF drivers versus the `hal_stub` host
fakes. CLion keeps each profile's resolve configuration separate and
switches with the active profile (the run configuration's `CONFIG_NAME`),
which is why every profile is kept rather than merged.

#### Toolchain and `-j 1`

`TOOLCHAIN_NAME` is the Dev Container toolchain ("Default", the system
toolset inside the container); the generator is left unspecified so CLion
uses Ninja. `GENERATION_OPTIONS` pins `-DCMAKE_BUILD_TYPE=Debug` so the
compile database carries debug info and CLion's default `CONFIG_NAME` of
`Debug` matches a configuration that exists.

`BUILD_OPTIONS` is `-j 1` on every profile. Each profile configures the
repository root (see the known limitation below), so its build tree holds
all the `*_build` custom targets, and Ninja would otherwise run them
concurrently: one `idf.py build` per subproject, each starting its own
Ninja with `cores + 2` jobs. `-j 1` serializes the subprojects the same way
`scripts/dev.py build` already does; each subproject still builds in
parallel internally, capped separately by `IDF_PY_BUILD_JOBS` (defaulted in
`scripts/idf.sh`, set in `docker-compose.yml`).

#### Known limitation

The profiles do not actually configure their subproject, so they provide no
code model. `GENERATION_DIR` is only the *build* directory; the *source*
directory comes from the single CMake workspace in `.idea/misc.xml`
(`CMakeWorkspace PROJECT_DIR="$PROJECT_DIR$"`), which is the repository root
for every profile. After a clean CLion rebuild every `cmake-build-*` tree
records `CMAKE_HOME_DIRECTORY=/project`, none contains a
`compile_commands.json`, and each codemodel names the root project with only
aggregate `UTILITY` targets. Code model, navigation, and tooltips come from
`scripts/dev.py clion-compdb`, which merges the subprojects' compile
databases into `.clion/compile_commands.json` for CLion to open as a
compilation-database project. The ELF run configurations still work because
they name the executable path explicitly.

### Offline backend archive

CLion installs the remote backend through the Toolbox agent, which downloads
a large `CLion-*.tar.gz` into the container. To avoid the downloadd you can
place it into your ~/Downloads folder, and place it into the container.

#### Download

[`CLion-2026.3.0.1.tar.gz`](https://download-cdn.jetbrains.com/cpp/CLion-2026.3.0.1.tar.gz?_gl=1*hqmpvq*_gcl_au*MTY1MDY1MTk3OS4xNzkwNjI3MTY2Li0uLS4xNzkwNzE1MjkyLjc4ODEyNDAyLjE3OTEwMzMxMzcuMTc5MTAzMzEzNg..*FPAU*MTY1MDY1MTk3OS4xNzkwNjI3MTY2*_ga*MTg4OTA5NTg0NC4xNzkwNjI3MTY2*_ga_9J976DJZ68*czE3OTUwMjg1MTUkbzI2JGcwJHQxNzk1MDI4NTM0JGo0MSRsMCRoMA..&_cl=Mjt7ImFsbEFsbG93ZWQiOnRydWUsImFsbG93U2FsZSI6ZmFsc2UsInJlZ2lvbiI6IkcwIiwiYW5zd2VyZWQiOnRydWUsInRpbWVzdGFtcCI6IjIwMjYtMDktMjhUMjA6MjY6MDUuNTA0WiJ9&Expires=1795114947&Signature=HhaZcIaq27pipi-AFDhfn~WZaU-~YZPu1lP6FK8loMyYCcsL5ea415C0HLbvtwydme43pBGuTSJ-1q28T8tne3ybLQLTdzRBXDJs3igLmNqJyxERexOG~yDZGsF70qwFUqfjeTIBKdMuo~hAjvmOQzZsEP94Nbgb4suMq~mZGhXgBlingQ1pw0pMVkLercE8ma0aoKbgiYHWmksXWQfmGcv03lin7t2E9zjs6XvZZJP1Thy5CtfPJTyFN-u5Tr48VA3GWCAJ6beXk4yvtvY6XxdQaG7-qtf9FomDQqNOmgUcxT~SWTvOGoTRuU5GJ0Hv~BtmZQT7Cjk2myyOMjBkMg__&Key-Pair-Id=K2PI9GMSMWJY0)

#### Install into container
```console
$ ./scripts/dev.py clion-archive
```
## Open CLion

1. Start CLion.
2. Close any open projects.
3. At the welcome screen, select **Remote Connections → ssh**.
4. Connect with `ssh -p 2222 dev@localhost`.
5. Set the project directory to `/project/.clion/compile_commands.json` and
   select **Open Project**.
6. Provide the path to your SSH key, `~/.ssh/id_rsa.pub`.

### CLion configuration notes

**ESP-IDF environment in CLion:** inside the Docker container, ESP-IDF's
environment is already sourced by the image entrypoint, so the
environment-file mechanism is typically unnecessary. If CLion complains about
missing `idf.py`, point its **Environment file** setting at
`/opt/esp/idf/export.sh` (a path inside the image) or leave it blank and rely
on the container's entrypoint.

**Recommended workflow:** use CLion for editing, code navigation, and CMake
configuration; use CLion's built-in terminal (`Alt+F12`) for `idf.py`
operations (build, flash, monitor, menuconfig).

## Run configurations

`clion-run-configs` writes every configuration under
`.idea/runConfigurations/`. All are named `verb: subject`, so they group by
task in the dropdown.

### Shell configurations

| Name | What it does |
|---|---|
| `build: all` | `scripts/dev.py build` — builds every subproject |
| `build: hal` | `scripts/dev.py build components/hal` |
| `build: simulator` | `scripts/dev.py build components/simulator` |
| `build: espidfcpp` | `scripts/dev.py build components/espidfcpp` |
| `flash: <project>` | `scripts/dev.py flash <project>` |
| `debug: <project>` | `scripts/dev.py debug --server <project>` |
| `shell` | `scripts/dev.py shell` — login shell with the IDF env |
| `test-linux` | `scripts/dev.py test-linux` — every host suite |
| `format-check` | `scripts/dev.py format-check` |

A component gets a `build:` configuration only when discovery finds an
ESP-IDF project under it, so `components/hwconfig` and header-only
`components/sml` have none, and a new test project adds its component's
button automatically. The `flash:` and `debug:` pair exists for every
discovered on-target project: `mcgowan`, `test-esp_timer-board`,
`wifi_ap_death`, and `unit-tests-esp32`. Each `debug:` entry starts the
OpenOCD debug server (`dev.py debug --server`) and does not attach a host
debugger.

### Native CMake build configurations

`build: mcgowan`, `build: donny`, `build: test-hal-stub`,
`build: test-esp_timer-stub`, `build: esp-idf-stability`, and
`build: unit-tests-linux` are native CLion CMake configurations. Each
activates its profile and builds the matching `<subproject>_build` aggregate
target; see the known limitation above for why they do not index sources.

### Linux executables

Each linux executable gets a build/run/debug trio:

- `run: donny` — the simulated application;
- `test: test-hal-stub`, `test: test-esp_timer-stub`,
  `test: esp-idf-stability`, and `test: unit-tests-linux` — the host suites;
- `debug: <name>` — the same body as its `run:`/`test:` sibling, so **Debug**
  is available directly from the dropdown.

`RUN_PATH`, not `TARGET_NAME`, carries the executable path: the root is
`project(... NONE)` and defines only `UTILITY` wrappers around `idf.py`, so
naming an ELF in `TARGET_NAME` makes CLion report "cannot find target". Host
binaries carry `-gdwarf-4 -ggdb` and debug at `-Og`, except the two
simulator projects and the two consolidated test drivers, which build at
`-O0` for predictable stepping. The CLion backend runs inside the same
container, so **Debug** works with breakpoints. `PROJECT_NAME` in every CMake
configuration is the root `project()` name, `esp32_sensors_subprojects`.

**Attach to process** is a different case: with the usual host
`ptrace_scope=1`, Yama allows `PTRACE_ATTACH` only from an ancestor.
`donny.elf` opts in with `prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY)`, so the
instance started by `scripts/donny.py` can be attached. Other linux ELFs must
be launched by **Debug**, or the host-wide `ptrace_scope` must be relaxed.

### Run, build, and debug from the menus

Use the run configuration selector in the toolbar (or **Run > Run...** /
**Run > Debug...**) to choose one.

- **Build:** select `build: all` or a `build: <component>` configuration and
  run it with **Run > Run '...'** (`Shift+F10`).
- **Run a linux executable:** select its `run:`/`test:` configuration and
  press `Shift+F10`. The before-launch task builds it first.
- **Debug a linux executable:** select its `debug:` configuration and press
  `Shift+F9`. Set breakpoints in the gutter (`Ctrl+F8`), then use the
  stepping and inspection controls in the **Debug** tool window (`F8`, `F7`,
  `Shift+F8`, `F9`).
- **Flash and monitor:** run `flash: mcgowan` (or another on-target
  project's `flash:` configuration).
- **Host tests:** run `test-linux`, or one suite's `test:` configuration.

Selecting a linux executable also activates the matching CMake profile. See
**Run > Edit Configurations...** to inspect the generated configurations.

### Debug the ESP32-S3 firmware (JTAG)

The generated `debug: mcgowan` run configuration starts the server in
CLion's terminal, which is inside the container CLion is attached to. Run it
with **Run > Run 'debug: mcgowan'** and wait for:

```console
debug: target stopped at app_main; OpenOCD serves gdb on :3333.
```

Then attach with a **GDB Remote Debug** configuration (**Run > Edit
Configurations... > + > GDB Remote Debug**):

| Field                 | Value |
| --------------------- | ----- |
| GDB debugger          | `xtensa-esp32s3-elf-gdb` |
| 'target remote' args  | `localhost:3333` |
| Symbol file           | `/project/mcgowan/build_esp32s3/mcgowan.elf` |
| Working directory     | `/project` |

The target is already halted at `app_main`, so **Debug** starts from there.
Do not start a second OpenOCD from the IDE: only one process can drive the
USB device. Stop the server configuration with Ctrl+C to end the session.

For another project, use its own `debug:` configuration and replace the
directory and ELF name; the gdb binary follows the target. See
[Developer.md](Developer.md), "Debugging the firmware (JTAG)", for port
selection, the build/flash flags, and the full attach contract.
