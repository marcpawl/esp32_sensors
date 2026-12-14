# The scripts

`scripts/` holds the container task runner and its supporting files.
Root guidance is in `../AGENTS.md`.

## `scripts/dev.py`

Run `./scripts/dev.py --help` for the command table. Commands are either
host-only (they refuse to run in the container) or run in the container
when invoked from the host. Set `ESP32_PORT` to target another serial
device.

Behaviour the help text does not explain:

- `shell` joins its arguments with spaces and runs the result through
  `bash -c` without quoting them. Pass one quoted command, not several
  words that only look quoted:
  ```bash
  ./scripts/dev.py shell "gh pr create --title 'A multi-word title' --body-file .git/pr.md"
  ```

  Quoting just the value on the host does not help: the quotes are dropped
  while joining. Prefer `--body-file`/`-F` for long text, with the file
  inside the repository (the container cannot see the host's `/tmp`).
- `ssh` is host-only: it reuses the long-running compose container, uses
  the host's read-only mounted `~/.ssh`, and publishes sshd on loopback
  port 2222 (`DEV_SSH_PORT` moves it). `up` and `down` are its host-only
  compose counterparts; `clion-archive` and `vscode-archive` are host-only
  too.
- `ci-skip --base <sha> --head <sha>` is host-only and prints one
  GitHub-output line, `skip_heavy=true|false`, always exiting 0. `true`
  means every changed file is Markdown or under `.idea/`, `.clion/`, or
  `.vscode/`, so CI may skip the build and checks; `false` — including an
  undeterminable diff (new branch, force-push) — means run everything.
- `vscode-archive` fills the host cache that `docker-compose.yml`
  bind-mounts as the container's `~/.vscode-server`. It takes the commit
  from the `code` CLI on `PATH`, reuses a tarball in `~/Downloads`, and
  never contacts the container. `up`, `ssh`, and every in-container
  command also create the cache directory first, because Docker would
  create it as root. See `../doc/VSCode.md`.
- `wifi` is host-only and selects the profiled, privileged `wifi`
  compose service. It joins arguments like `shell`, but runs them through
  a login shell in that service. The service starts as root to receive its
  capabilities, then drops to the work tree's owner, so commands run as
  that user and leave no root-owned files. The service is opt-in and
  privileged, so it is never used by builds, tests, CI, or CLion helpers.
- `qc` is the local quality gate: from any directory it runs `format`,
  `build`, `test-linux`, `test-spreadsheet`, and `clang-tidy` over the whole
  repository, in that order, stopping at the first failure. The privileged `wifi test-linux` run
  is not included: `test-linux` only discovers suites under `tests/` and
  `unit-tests/`, while `wifi_hwsim` is an executable, so it would repeat the
  same suites.
- `test-spreadsheet` runs `spreadsheet/test/` with Node's test runner in the
  container. It covers the receiver's pure decisions (validation, duplicate
  detection, ordering, column placement) and needs no Google account; the
  files that touch the sheet are exercised by a real deploy instead.
- `update spreadsheet login` runs `clasp login --no-localhost` in the
  container and reads the desktop client at `spreadsheet/oauth-client.json`.
  The token lands in the host's `~/.cache/esp32dev/clasprc.json`, which
  compose mounts into the container.
- `update spreadsheet actions <project-id>` writes a run-time, git-ignored
  `spreadsheet/.clasp.json`, pushes, and updates the project's existing
  web-app deployment instead of creating a second one, so the `/exec` URL is
  stable. It then GETs the URL and requires the JSON body: the status is not
  a signal, because a success answers `302` and a rejection answers `200` with
  an HTML page. The project ID is an argument, never a file, so no user's
  script project is named in the repository.
- `git ship [--dry-run]` runs on the host and re-executes in the container
  with a token from `GH_TOKEN`, `GITHUB_TOKEN`, or `gh auth token`. It reads
  `.git/commit_msg.txt`, `.git/pr_title.txt`, and `.git/pr_body.md`, and
  refuses unless all three are valid. It fetches `origin/v0.1`, creates
  `devpy/<subject-slug>` when the branch is protected, stages with
  `git add -A`, commits with `-F`, and pushes with `-u`; a clean index
  skips the commit but still pushes. It then checks and repairs the merge
  settings, creates a draft or updates the open pull request, appends the
  `pull_request:` trailer, marks the request ready, and deletes the files
  only after success. `--dry-run` is read-only and prints the branch point,
  commits, pull request state, and file states.
- `git remove stale branches` runs on the host. It fetches and prunes
  `origin`, then refuses to continue unless local `v0.1` and `origin/v0.1`
  are identical, explaining whether local is ahead, behind, or diverged.
  Branches merged into `v0.1` are listed by side (local, origin, or both)
  and deleted only after a yes/no prompt. A branch whose local and origin
  tips differ is skipped and explained, because deleting either side could
  lose commits. `v0.1` and the current branch are never deleted.
- `debug` resolves the board's USB-Serial/JTAG device from
  `ESP32_DEBUG_PORT` (tty path, `/dev/serial/by-id` name, or USB serial)
  and prints the value it uses. A single plugged-in device is detected
  automatically; none or several are errors that list what was found. The
  directory defaults to the caller's working directory, resolved before the
  container hop, and must name exactly one non-`linux` ESP-IDF project.
  `--build/--no-build` and `--flash/--no-flash` are last-one-wins, with
  flash-but-no-build as the default. Interactive mode sources the
  project's generated `<build>/gdbinit/gdbinit` and stops at `app_main`;
  `--server` runs a one-shot gdb that detaches, leaving the target halted
  at `app_main` with OpenOCD on port 3333 until Ctrl+C. OpenOCD is started
  in its own session so a terminal Ctrl+C reaches gdb, and is stopped in a
  `finally` so no process is left holding the USB device. A session whose
  gdb port 3333 is already listening is refused before the USB device is
  touched, and a failed flash prints `_serial_conflict_hint()`.
- `flash` and `monitor` take an optional directory and search it
  recursively for one built ESP32 application, defaulting to the caller's
  working directory. With none there, the search climbs to the enclosing
  ESP-IDF project and stops, so an unbuilt project never selects a
  sibling's binary. Several matches are listed and the command exits 1;
  `linux` and analyzer build trees never count, and the chosen ELF is
  printed. Both pass `ESP32_PORT` to `idf.py` as `-p`, as does
  `menuconfig`: with both board USB ports plugged in, autodetection can
  select the USB-JTAG port and fail to flash.
- `build`, `test-linux`, `test-esp32`, and `clang-tidy` fetch missing
  submodules first.
- `build` and the test commands take directories only. `format`,
  `format-check`, `format-check-staged`, and `clang-tidy` take files or
  directories, expand globs, reject scopes outside the repository or
  inside vendored trees, and default to the current directory.
- `build` and the test commands discover ESP-IDF projects on disk: a
  project is a directory whose `CMakeLists.txt` includes ESP-IDF's
  `project.cmake`. `test-linux` picks `linux` projects under `tests/` or
  `unit-tests/`; `test-esp32` runs the other test projects through their
  `test.py` driver.
- Named paths are processed from the lowest platform layer to the highest
  (`LAYER_ORDER` comes from the `platform_layers` skill).
- `build`, `build --analyzer`, and the linux tests call `set-target` only
  when a build tree is new or records a different target: it deletes
  ninja's dependency log and forces a full rebuild.
- Every `linux` project builds our C++ with UBSan and ASan; `build
  --analyzer` is a separate static check that never produces objects or
  links an ELF. It configures its own `build_*_analyzer` trees, so it never
  shares a CMake cache with a normal build and needs no `clean` between the
  two. See the `cmake` skill.

## Output

`build`, `build --analyzer`, `clang-tidy`, `format`, `format-check`,
`format-check-staged`, `pycodestyle`, `test-linux`, `test-esp32`,
`test-spreadsheet`, `self-check`, and `git ship` follow one output contract:

- **Success is one line**: `build: ok (6 projects, 1:13)`,
  `clang-tidy: ok (104 sources, 2:31)`, `self-check: ok (523 tests, 10s)`.
  A command that prints nothing else and exits zero succeeded.
- **Failure prints only the failing material**: the ninja `FAILED:` block,
  an analyzer report, clang-tidy diagnostics, `clang-format` stderr,
  pycodestyle's report, Unity `:FAIL` assertions, or an unittest traceback.
  A tool that fails without a recognised marker keeps the last 40 lines
  instead of vanishing. Output of units that already passed is dropped.
- **A long quiet command ticks a heartbeat** on stderr every 30 s with the
  elapsed time and the most recent line, so a 15-minute build is visibly
  alive rather than apparently hung.
- **Quiet is automatic** when stdout or stderr is not a terminal — an
  agent, a pipe, CI. The host decides and forwards the decision to the
  container as `DEV_OUTPUT`, because compose gives the container no TTY.
- **`--verbose` / `DEV_VERBOSE=1`** restores the live output (also
  accepted as **`--no-quiet`**), and **`--quiet` / `DEV_QUIET=1`** forces
  quiet in a terminal. Flags beat environment variables.
- **Interactive commands are exempt** and always stream: `flash`,
  `monitor`, `menuconfig`, `shell`, `ssh`, and the CLion and VS Code
  helpers.
- **The entrypoint banner is silenced in quiet mode** by bypassing
  `/opt/esp/entrypoint.sh` (it sources `export.sh`, whose ~18 lines print
  before `dev.py` can capture them) and sourcing the environment with its
  output discarded.

## CLion helpers

- `clion-compdb` merges subproject databases into git-ignored
  `.clion/compile_commands.json`; run `build` first, then reload CLion.
  The first database listing a source wins, so chip include paths and
  defines win for sources built on several targets.
- `clion-run-configs` (re)generates, from repository metadata, the
  git-ignored `.idea/cmake.xml` profiles, every run configuration under
  `.idea/runConfigurations/` (shell, CMake build, and linux ELF run/test/
  debug), and the `.idea/esp32_sensors.iml` module with CLion's analysis
  exclusions. Re-run it after cloning and after adding, removing, or
  renaming a project.
- `clion-build` runs `build`, `clion-compdb`, and `clion-run-configs` over
  the whole repository in that order, stopping at the first failure. It is
  the one step to repeat after changing a build file or adding a project,
  because the database and configurations come from the build it just
  produced.
- `clion-manual-test` is a host-only wizard for the tooltip workflow; it
  refuses CI and a running CLion. See `scripts/clion_manual_test.py`.

## `scripts/test_dev.py`

Stdlib-`unittest` tests for `dev.py`, run by `./scripts/dev.py self-check`.
Add coverage there when changing `dev.py`.

## Other files

- `dev.py-completion.bash` — bash completion via `dev.py complete
  <words...>`, which also walks nested commands such as
  `git remove stale branches`.
- `idf.sh` — establishes the ESP-IDF environment for the root aggregator,
  sourcing `$IDF_PATH/export.sh` when needed.
- `on_target_driver.py` — the serial loop, port lookup, and flash call shared
  by the on-target `test.py` drivers. A line that starts with an ESP-IDF
  panic prefix ends the run as a failure, so the suite cannot reboot and
  then print a pass sentinel. `test_on_target_driver.py` covers it in
  `self-check`.
