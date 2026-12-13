# Repository Overview

## Project

- Production target: ESP32-S3 firmware (`mcgowan/`); host suites build for
  the ESP-IDF `linux` target.
- C++26 for firmware and components; Python for scripts.
- The pinned ESP-IDF toolchain runs in Docker; see `docker/AGENTS.md`.
- Follow the `cpp-coding-standards`, `cpp_qc`, `python_qc`, `cmake`, and
  `markdown` skills when changing code, build files, or documents.

All builds run inside the Docker dev environment; see `docker/AGENTS.md`.
Use `./scripts/dev.py` for builds, tests, formatting, and analysis; see
`scripts/AGENTS.md` for behaviour that `--help` does not explain.

## Layout

- `mcgowan/` — the firmware; `main/` is the ESP-IDF component, `src/` the
  application code.
- `components/` — reusable components; each owns its host/on-target tests.
- `third_party/` — vendored code and the `sml` submodule; see
  `third_party/AGENTS.md` before touching either.
- `doc/` — developer docs; `doc/AGENTS.md` says when to read them.
- `wokwi/` — the Wokwi project for the ESP32-S3 test firmware; see
  `wokwi/Wokwi.md`.
- `.opencode/` — skills and slash commands; OpenCode discovers them.

The root `CMakeLists.txt` is a plain aggregator, not an ESP-IDF project:
one build covers every subproject. Each subproject is its own ESP-IDF
project with a build directory named after its target. ESP-IDF scans
`EXTRA_COMPONENT_DIRS` one level deep, so component projects name their
own grouping directory as well as `components/`.

## Development workflow

- Open one container shell with `./scripts/dev.py shell` and reuse it:
  each wrapper call otherwise starts and discards a container.
- Flash and monitor with `./scripts/dev.py flash [DIRECTORY]`; the host
  `/dev` tree is mounted into the container. The directory selects one
  built ESP32 application (default: the current directory; from the
  repository root, name a project such as `mcgowan`).
- CLion setup and the merged compilation database are in the `clion` skill.
- Plans live in `doc/plans/` and completed plans move to `doc/plans/archive/`;
  the `interview` skill defines their naming, contents, and upkeep, and the
  `plan_execution` skill defines how an agreed plan is delivered.

## Testing

- `./scripts/dev.py test-linux [DIRECTORY]` builds and runs the host
  suites (ESP-IDF `linux` + Unity), stopping on the first failure; a
  directory limits the run to suites in or under it.
- `./scripts/dev.py test-esp32 [DIRECTORY]` builds, flashes, and runs the
  on-target suites through their `test.py` drivers.
- `./scripts/dev.py test-spreadsheet` runs the spreadsheet receiver's
  pure-logic tests with Node's test runner; see `doc/spreadsheet.md`.
- Host suites run with UBSan and ASan; `build --analyzer` is a separate
  static check. See the `cmake` skill.
- Keep hardware interactions behind thin interfaces so logic stays
  host-testable. Pure logic belongs in `components/logic/liblogic`;
  firmware-only sources go in `mcgowan/src/` and must be listed both in
  `mcgowan/main/CMakeLists.txt` and in the logic test project's
  `main/CMakeLists.txt`.

Coverage belongs to the owning component's `AGENTS.md`, not this file.

## Quality gates

Run every gate through `./scripts/dev.py` and fix what it reports; the
gates, their order, and the fixing policy are in the `quality_checks` skill.
Compiler warnings are errors in this repository's own code:
`cmake/compiler-warnings.cmake` re-enables the categories ESP-IDF
downgrades, while ESP-IDF and `third_party/` keep their upstream defaults.
Suppress a warning from code we do not own at the offending `#include`
with a diagnostic pragma (see `cpp-coding-standards`), not by relaxing
flags.

## Agent interaction

- Load the `interview` skill for every task that is not simple. A simple task
  is one narrow, unambiguous operation, such as committing, pushing, and
  creating a non-draft pull request; anything larger uses the interview's
  plan-and-buckets workflow.
- Once a plan is agreed, load the `plan_execution` skill and work its buckets
  one at a time, stopping for review after each.
- When a bug turns up during a task, follow the `bug_found` skill.
- Explain the plan and each step before doing the work.
- If more than five minutes has passed after output that needs a user
  response, output `DONE!` and ring the bell five times.
