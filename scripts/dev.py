#!/usr/bin/env python3
#
# ESP32 Solar-Powered Thermometer Logger — container task runner.
#
# Every build/flash/test/lint task runs inside the ESP-IDF dev container so the
# host stays clean and the toolchain is reproducible. This wrapper is the
# single entry point used by the CLion run configurations (see
# .idea/runConfigurations/*.xml) and the AGENTS.md workflow, so the compose
# specifics live in one place.
#
# Usage:
#   scripts/dev.py [pull|image|up|down|submodules|git|clean|build|\
#                   flash|monitor|menuconfig|debug|test-linux|test-esp32|\
#                   self-check|ci-skip|format|format-check|format-check-staged|\
#                   pycodestyle|clang-tidy|qc|install-hooks|shell|ssh|\
#                   clion-archive|vscode-archive|clion-compdb|\
#                   clion-manual-test|clion-run-configs|clion-build]
#   scripts/dev.py --help        # full help, including per-command details
#
# Environment:
#   ESP32_PORT   Serial device for flash/monitor/menuconfig (optional). It is
#                passed to idf.py as `-p`; docker-compose.yml forwards the
#                host's value into the container.
#   ESP32_DEBUG_PORT  The board's USB-Serial/JTAG device for `debug`
#                (optional). Accepts the tty path, the /dev/serial/by-id name,
#                or the USB serial; a single plugged-in device is detected
#                automatically. docker-compose.yml forwards it too.
#   DEV_QUIET    Print only a one-line summary (or the failing material) even
#                in a terminal. Same as `--quiet`.
#   DEV_VERBOSE  Stream every command's output even without a terminal. Same as
#                `--verbose` (also accepted as `--no-quiet`). Without either,
#                output is quiet unless both stdout and stderr are a terminal.
#   DEV_SSH_PORT Host port for `ssh` (optional; default 2222). Set it when
#                2222 is taken or several checkouts run at once.
#   GH_TOKEN     GitHub token for `gh` inside the container (optional;
#                GITHUB_TOKEN is accepted too). docker-compose.yml passes
#                whichever is set on the host, and `gh` prefers it over any
#                stored credential. See Developer.md, "GitHub CLI (`gh`) in
#                the container".
#
"""Container task runner for the ESP32 thermometer logger."""

from __future__ import annotations

import argparse
import glob
import hashlib
import json
import os
from pathlib import Path
import platform
import queue
import re
import shlex
import shutil
import signal
import socket
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
from typing import Callable, Iterable, Mapping, NamedTuple, TypeVar
import urllib.error
import urllib.request
import xml.etree.ElementTree as ET

from clion_manual_test import (
    CLION_LAUNCHER_ENV,
    PROJECT_OPEN_PENDING,
    PROJECT_OPEN_READY,
    PROJECT_OPEN_WRONG,
    find_clion_launcher,
    prompt_yes_no,
    run_manual_test,
)

# Always operate from the repository root, regardless of the caller's cwd.
REPO_ROOT = Path(__file__).resolve().parent.parent

# Stale-branch cleanup is defined against one long-lived branch. It is the
# only protected name: it is never listed or deleted, and both sides must
# match before anything else is considered.
VERSION_BRANCH = "v0.1"
VERSION_REMOTE = "origin"

# `git ship` keeps the agent-written text in repository-local files: the
# container cannot see a host file under /tmp, and a fixed path means the
# caller never has to quote a multi-line message.
SHIP_COMMIT_FILE = Path(".git/commit_msg.txt")
SHIP_PR_TITLE_FILE = Path(".git/pr_title.txt")
SHIP_PR_BODY_FILE = Path(".git/pr_body.md")
SHIP_FILES = (
    ("commit message", SHIP_COMMIT_FILE),
    ("PR title", SHIP_PR_TITLE_FILE),
    ("PR body", SHIP_PR_BODY_FILE),
)
SHIP_TITLE_COLUMNS = 72
PROTECTED_BRANCH_RE = re.compile(r"^v[0-9]+\.[0-9]+(?:\.[0-9]+)?$")

# A change confined to these paths cannot affect the build, the tests, or the
# static checks, because CI never reads editors or documentation. `ci-skip`
# reports that so every CI caller shares one definition; keep both tuples next
# to `ci_irrelevant_only`.
CI_IGNORED_PREFIXES = (".idea/", ".clion/", ".vscode/")
CI_IGNORED_SUFFIXES = (".md",)

# Root under which the project is mounted inside the dev container. Paths in
# arguments addressed to the container (`build /project/components`) are mapped
# onto `REPO_ROOT`, and paths handed to a container re-exec are mapped back.
CONTAINER_PROJECT_ROOT = "/project"

# Directories whose C/C++ sources are checked/formatted by clang-format. The
# file list is discovered via git (`source_files`), and deliberately covers
# untracked files as well as tracked ones, so a source that exists but has not
# been `git add`ed is still formatted. Discovering the files through git keeps
# the walk to source trees (no build output, no missing-glob errors). Keep this
# Keep this in sync with the quality gate ordering documented in the skills.
ROOTS = (
    "mcgowan",
    "components",
    "scripts",
    "unit-tests",
)

# Platform layers from `.opencode/skills/platform_layers/SKILL.md`, lowest
# first. The second value follows the skill's walk order within a layer.
# Longest matching prefix wins, so a nested component or test project refines
# the order of its parent. Unlayered paths (the repository root, `components`
# itself, and tooling) sort before the stack; paths sharing a key keep their
# input order.
UNLAYERED_ORDER = (-1, 0)
LAYER_ORDER: tuple[tuple[str, tuple[int, int]], ...] = (
    # Layer -1 is the ESP-IDF stability suite: it pins the private linux
    # flash-emulation API that persistent NVS depends on, so it must fail
    # before any other host suite runs.
    ("unit-tests/esp-idf-stability", (-1, 0)),
    ("components/utility", (0, 0)),
    ("components/utility/tests", (0, 1)),
    ("components/hal/hal_stub", (1, 0)),
    ("components/hal/hal_hwsim", (1, 1)),
    ("components/hal/tests/test-hal-stub", (1, 1)),
    ("components/hal/tests/esp_timer", (1, 2)),
    ("components/hal/tests", (1, 1)),
    ("components/hal", (1, 0)),
    ("components/espidfcpp/libespidfcpp", (2, 0)),
    ("components/espidfcpp/tests", (2, 1)),
    ("components/espidfcpp", (2, 0)),
    ("components/logic/liblogic", (3, 0)),
    ("components/logic/tests", (3, 1)),
    ("components/simulator/libsimulator", (4, 0)),
    ("components/simulator/tests", (4, 1)),
    ("components/simulator", (4, 0)),
    ("mcgowan", (5, 0)),
    ("components/simulator/exe/donny", (5, 1)),
    ("components/simulator/exe/wifi_hwsim", (5, 2)),
    ("components/simulator/exe/donny_hwsim", (5, 3)),
    ("unit-tests/unit-tests-linux", (6, 1)),
    ("unit-tests/unit-tests-esp32", (6, 2)),
    ("unit-tests", (6, 0)),
)

_T = TypeVar("_T")

EXTENSIONS = (".cpp", ".hpp", ".h", ".cc", ".cxx")

# Vendored third-party trees (both the `third_party/json` component and the
# `third_party/sml` submodule). Nothing here is ours to fix, so it is excluded
# from every check: clang-format and pycodestyle skip it outright, and
# clang-tidy skips it through `_is_vendored`.
VENDORED_DIRS = ("third_party",)

# Python sources are linted by `pycodestyle` (see `cmd_pycodestyle`). Unlike
# the C/C++ list, the search covers the whole repository rather than ROOTS,
# for two reasons: the interesting files are extensionless Python shebang
# scripts (e.g. future tooling) and sources outside the C/C++ trees.
# `third_party/` is dropped by `_select_python_sources`, and `.gitignore`d
# build output never appears because git is the enumerator.
PYTHON_EXTENSIONS = (".py",)

# A first line naming a Python interpreter: `#!/usr/bin/env python3`,
# `#!/usr/bin/python`, `#!python3.12`, ... Matched against bytes, because the
# file is read in binary to avoid decoding a shebang that is not valid UTF-8.
PYTHON_SHEBANG = re.compile(rb"^#![^\n]*\bpython[0-9.]*\b")

# pycodestyle's own defaults are used deliberately: PEP 8, 79 columns. Passing
# `--max-line-length` or any other flag here would make this command and a bare
# `pycodestyle` disagree, so the repository conforms to the tool rather than
# the other way round. Kept as a constant so the argv is built in one place.
PYCODESTYLE_ARGS: tuple[str, ...] = ()

# Git submodules holding vendored third-party code the build needs. A bare
# clone leaves each submodule directory empty, so the build/test/lint commands
# fetch them first, and `scripts/dev.py submodules` (CI step) does so
# explicitly.
#
# `third_party/sml` is boost-ext/sml (https://github.com/boost-ext/sml),
# pinned to tag **v1.2.0** via the gitlink recorded in .gitmodules. The
# `components/sml` component exposes its headers to `liblogic`, which uses it
# for the application state machines. Its sources are NOT ours: they sit
# outside ROOTS (so clang-format never touches them) and are excluded from
# clang-tidy
# (see `_is_vendored`).
SUBMODULES = ("third_party/sml",)

# A file whose presence proves a submodule is actually checked out. Its absence
# means the gitlink was not fetched (fresh clone, or
# `--no-recurse-submodules`).
SUBMODULE_MARKERS = {
    "third_party/sml": "third_party/sml/include/boost/sml.hpp",
}

# clang-format style files. Style is discovered by searching *upward* from each
# source file, so a nested one (e.g. `DisableFormat: true` over vendored code)
# overrides the root `.clang-format`. `format-check-staged` must reproduce that
# search in its temp tree, or it would check a different style than `format`
# and reject commits that `format` leaves untouched.
STYLE_FILE_NAMES = (".clang-format", ".clang-format-ignore")

# Docker dev image: the prebuilt ESP-IDF v6.1 image plus this project's tooling
# (gh, PyGithub, esp-clang). It is pinned in docker-compose.yml too; the tag is
# never moved, so update it in both places (test_dev.py asserts they agree).
# `LOCAL_IMAGE` is only what `image` (a local rebuild) produces, for trying out
# Dockerfile changes.
DEV_IMAGE = "marcpawl/esp-idf:20261207"
LOCAL_IMAGE = "esp32-sensors-dev:local"

# The image's Dockerfile and its build context. Both live in `docker/`, next to
# `docker-compose.yml` (whose `build.context` is `.` relative to its own
# directory), so `image` must not assume the repo root is the context.
DOCKER_DIR = "docker"
DOCKERFILE = f"{DOCKER_DIR}/Dockerfile"

# User baked into DEV_IMAGE, and where ccache lives under a writable HOME. A
# container run as any *other* uid (a host user, or a CI runner whose uid is
# 1001) has no passwd entry in the image, so `$HOME` would be unusable and
# ccache would fail with "ccache: error: Permission denied". `compose_run`
# therefore pins HOME (and CCACHE_DIR) explicitly.
CONTAINER_UID = 1000
HOME_CACHE_DIR = ".cache/ccache"

# SSH into the long-running dev container (`ssh`). The image's entrypoint
# starts sshd as the container user on this unprivileged port (see
# docker/Dockerfile), and docker-compose.yml publishes it on the host's
# loopback interface. sshd accepts the host's own public keys, which reach the
# container through the existing read-only `~/.ssh` bind mount, so no key is
# generated or copied.
DEV_SSH_SERVICE = "dev"
DEV_SSH_CONTAINER_PORT = 2222
DEV_SSH_HOST = "127.0.0.1"
DEV_SSH_USER = "dev"
DEV_SSH_PUBLIC_KEYS = (
    "authorized_keys",
    "id_ed25519.pub",
    "id_ecdsa.pub",
    "id_rsa.pub",
)
DEV_SSH_START_TIMEOUT_SECONDS = 30.0

# Opt-in, privileged compose service for real Linux WiFi work. It is behind a
# compose profile so `up`, CLion, CI, and every normal build keep using the
# unprivileged `dev` service. It starts as root for its capabilities and then
# drops to the work tree's owner.
WIFI_SERVICE = "wifi"

# `clion-archive` seeds the remote backend archive that the Toolbox agent
# downloads into the container, so CLion can install the backend without
# fetching ~1.9 GB from the network. Toolbox names a downloaded archive
# `<first 9 hex of sha256>-<filename from the download URL>`, and its
# downloader treats an existing file at that path as a cached download.
TOOLBOX_DOWNLOAD_DIR = "/home/dev/.cache/JetBrains/Toolbox/download"
TOOLBOX_LOG = (
    "/home/dev/.local/share/JetBrains/Toolbox/logs/toolbox-cli.latest.log"
)
# A character class keeps `pkill -f` from matching the shell that runs it,
# whose command line also contains this text (the `ps | grep [p]attern` trick).
TOOLBOX_AGENT_REGEX = "com.jetbrains.toolbox.[M]ainKt"
CLION_ARCHIVE_PATTERN = "CLion-*.tar.gz"
# A running CLion has its install path in `/proc/<pid>/cmdline` (for example
# `.../Toolbox/apps/clion/bin/clion`). Matching a path component rather than
# the bare word "clion" avoids matching this script's own `clion-manual-test`
# argument. The optional version suffix and `-` cover `clion1` and
# `clion-radler`.
CLION_PROCESS_MARKER = re.compile(r"/clion(?:[0-9]+)?(?:/|$|[\s-])")

# VS Code's Remote-SSH and Dev Containers clients install the server into the
# container's `~/.vscode-server`, which is ephemeral: a recreated container
# downloads it again (minutes, on a slow link). docker-compose.yml mounts this
# host directory at both places the container's `$HOME` can point to, so the
# installed server survives. `vscode-archive` seeds it from a cached tarball.
# The directory is relative to the host's home, like HOME_CACHE_DIR.
VSCODE_SERVER_CACHE = ".cache/esp32dev/vscode-server"

# The `clasp` OAuth token. `clasp` reads `$HOME/.clasprc.json`, and the dev
# container is recreated per command, so docker-compose.yml binds this host
# file there; `_ensure_clasp_credentials_file` creates it before the container
# starts. Relative to the host's home, like VSCODE_SERVER_CACHE.
CLASP_CREDENTIALS = ".cache/esp32dev/clasprc.json"
# The commit-specific server archive a VS Code client would download. The
# quality segment is the CLI's machine name (`quality_download_segment` in
# vscode's cli/src/update_service.rs); the archive's top-level directory is
# `vscode-server-linux-<arch>`.
VSCODE_SERVER_URL = (
    "https://update.code.visualstudio.com/commit:"
    "{commit}/server-linux-{arch}/{quality}"
)

# The CLI caches a server as `cli/servers/<Quality>-<commit>/server`, where
# `<Quality>` is the Display spelling from vscode's cli/src/options.rs while
# the URL uses its machine name. Keyed by whatever a `product.json` or a
# command-line option may say.
VSCODE_QUALITIES = {
    "stable": ("Stable", "stable"),
    "insider": ("Insiders", "insider"),
    "insiders": ("Insiders", "insider"),
    "exploration": ("Exploration", "exploration"),
}

# `code --version` prints the platform as x64/arm64/armhf, the same token the
# server archive uses; the other spellings are what `platform.machine()` gives.
VSCODE_ARCHITECTURES = {
    "x64": "x64",
    "arm64": "arm64",
    "armhf": "armhf",
    "x86_64": "x64",
    "amd64": "x64",
    "aarch64": "arm64",
    "armv7l": "armhf",
}

# ESP-IDF's locations in the dev image: `IDF_PATH` is a Docker ENV in the
# official base image, and `/opt/esp/entrypoint.sh` exports `IDF_TOOLS_PATH`
# before the container's command starts. sshd starts listening with a cleared
# environment (see docker/Dockerfile), so an SSH session inherits neither and
# `export.sh` would look for the toolchain under the user's home and fail. The
# remote command restores them as defaults, so the session uses the baked
# toolchain.
DEV_IDF_PATH = "/opt/esp/idf"
DEV_IDF_TOOLS_PATH = "/opt/esp"

FORMAT_ARGS = ("--dry-run", "--Werror")

# The repo root is not an ESP-IDF project; it aggregates the subprojects
# (each a standalone ESP-IDF project with its own build directory):
#
#   mcgowan/  ESP32-S3 firmware
#                                        -> mcgowan/build_esp32s3/mcgowan.bin
#   components/hal/tests/test-hal-stub/
#             host tests for components/hal/hal_stub (linux target)
#                                             -> .../test-hal-stub/build_linux
#   components/simulator/exe/donny/
#             linux-emulated application (hal_stub, linux target)
#                                              -> .../donny/build_linux
#   unit-tests/unit-tests-linux/
#             consolidated host Unity runner (`linux`)
#                            -> unit-tests/unit-tests-linux/build_linux
#   unit-tests/unit-tests-esp32/
#             consolidated on-target Unity runner (esp32s3)
#                         -> unit-tests/unit-tests-esp32/build_esp32s3
#
# Build directories are named after the ESP-IDF target so the esp32s3 and
# linux builds stay separate.
# Directory (repo-relative) where each project the firmware and test commands
# operate on directly lives. Only the firmware sits at the repository root; the
# test projects live under `components/<layer>/tests/` and the simulator
# application under `components/simulator/exe/`. The set of subprojects is not
# this list: it is discovered on disk (see `_discover_projects`). The per-layer
# test projects live under `components/<layer>/tests/` and the two consolidated
# drivers under `unit-tests/`.
FIRMWARE_DIR = "mcgowan"
HAL_STUB_TEST_DIR = "components/hal/tests/test-hal-stub"
DONNY_DIR = "components/simulator/exe/donny"
WIFI_HWSIM_DIR = "components/simulator/exe/wifi_hwsim"
DONNY_HWSIM_DIR = "components/simulator/exe/donny_hwsim"
ESP_TIMER_STUB_DIR = "components/hal/tests/esp_timer/stub"
ESP_TIMER_BOARD_DIR = "components/hal/tests/esp_timer/board"
ESP_IDF_STABILITY_DIR = "unit-tests/esp-idf-stability"
ESP_IDF_STABILITY_VERSION_FILE = "validated-idf-version.txt"
ESP_IDF_STABILITY_SUBPROJECT = "esp-idf-stability"
UNIT_TESTS_LINUX_DIR = "unit-tests/unit-tests-linux"
UNIT_TESTS_ESP32_DIR = "unit-tests/unit-tests-esp32"


class Project(NamedTuple):
    """An ESP-IDF project found on disk.

    `name` is the CMake `project()` name, which also names the application
    binary; `target` is the ESP-IDF target selected by the project's committed
    `sdkconfig.defaults`.
    """

    directory: Path
    name: str
    target: str


class FlashBinary(NamedTuple):
    """One flashable ESP-IDF build tree found on disk.

    `build_directory` holds the application ELF that `idf.py` links for the
    project, and `elf` is that binary. The bootloader's own ELF lives in a
    subdirectory and is never this one.
    """

    project: Path
    build_directory: Path
    target: str
    elf: Path


class DebugPort(NamedTuple):
    """A USB-Serial/JTAG device `debug` can drive.

    `path` is the host tty, `serial` the chip's USB serial number (what
    OpenOCD selects with `adapter serial`), and `by_id` the stable
    `/dev/serial/by-id` name that carries both.
    """

    path: str
    serial: str
    by_id: str


# The board's own USB-Serial/JTAG peripheral is the debug transport. OpenOCD
# claims it by USB serial, so the tty the host shows is only a way to name the
# device; `ESP32_DEBUG_PORT` accepts any of the three forms in `DebugPort`.
DEBUG_PORT_ENV = "ESP32_DEBUG_PORT"
DEBUG_BY_ID_DIR = Path("/dev/serial/by-id")
# e.g. usb-Espressif_USB_JTAG_serial_debug_unit_A4:CB:8F:D9:83:68-if00
_DEBUG_BY_ID = re.compile(
    r"^usb-Espressif_USB_JTAG_serial_debug_unit_(.+)-if\d+$"
)

# OpenOCD's gdb server port and the time `debug` allows it to come up and the
# target to reach app_main. A board that boots slowly still fits in two
# minutes; a board running other firmware fails instead of hanging forever.
DEBUG_GDB_PORT = 3333
DEBUG_OPENOCD_TIMEOUT = 30.0
DEBUG_APP_MAIN_TIMEOUT = 120.0


# A directory is an ESP-IDF project when its top-level CMakeLists.txt includes
# ESP-IDF's project.cmake. Components and the root aggregator do not, so this
# tells the projects apart from the component libraries they build.
ESPIDF_PROJECT_MARKER = "tools/cmake/project.cmake"

# A discovered project is a test suite only when it sits under one of these
# directories. `tests/` holds the per-component suites; `unit-tests/` holds the
# consolidated drivers. Host *applications* such as `donny` target `linux` but
# are not tests, and the on-target test projects are selected by target.
TEST_PROJECT_DIRS = frozenset({"tests", "unit-tests"})

# Target assumed for a project whose committed defaults do not name one.
DEFAULT_TARGET = "esp32s3"


FW_BUILD_DIR = "build_esp32s3"
TEST_BUILD_DIR = "build_linux"
ROOT_BUILD_DIR = "build_root"
# `build --analyzer` owns a separate tree per project. Sharing a tree with a
# normal build lets the analyzer's reconfigure rewrite the same CMake cache,
# ninja files, and generated config, which is why a `clean` used to be needed
# between the two. Keeping the trees apart makes either order safe.
FW_ANALYZER_BUILD_DIR = "build_esp32s3_analyzer"
TEST_ANALYZER_BUILD_DIR = "build_linux_analyzer"
ANALYZER_BUILD_DIRS = (FW_ANALYZER_BUILD_DIR, TEST_ANALYZER_BUILD_DIR)

# The root aggregator rejects subproject names that no longer exist. Pass the
# current list on every configure so a `build_root` cache from an older
# checkout cannot keep naming removed projects and abort the build.
ROOT_SUBPROJECTS = (
    "mcgowan",
    "test-hal-stub",
    "donny",
    "wifi-hwsim",
    "donny-hwsim",
    "test-esp_timer-stub",
    "test-esp_timer-board",
    "esp-idf-stability",
    "unit-tests-linux",
    "unit-tests-esp32",
)

# CLion's compilation-database project is kept in its own directory: CLion
# writes a `.idea/` next to the compile_commands.json it imports, and doing
# that in the repo root would overwrite the tracked CMake project's config.
# The files it resolves are still rooted at /project; see AGENTS.md.
CLION_DB_DIRECTORY = ".clion"

# Generated CLion run configurations live here, written from scratch by
# `scripts/dev.py clion-run-configs` (with `.idea/cmake.xml` and the module).
# They are git-ignored: CLion rewrites and reorders them as it edits.
CLION_RUN_CONFIG_DIR = ".idea/runConfigurations"

# CLion's module definition. `clion-run-configs` generates it from the
# discovered projects and the rendered `.idea/cmake.xml`; it is git-ignored
# because CLion rewrites the exclusion list while it edits, which would
# otherwise show up as a change in every working tree.
CLION_MODULE_FILE = ".idea/esp32_sensors.iml"

# CLion would launch these linux ELFs without the wifi service's privileges.
# They are built by the root aggregator but run only through `dev.py wifi`.
PRIVILEGED_LINUX_PROJECTS = frozenset({WIFI_HWSIM_DIR, DONNY_HWSIM_DIR})

# Directories never descended into while discovering projects. Build output
# holds no sources, `.git` is not a tree of either, and the vendored trees are
# not ours to build. CLion's per-subproject build trees (`cmake-build-*`) are
# pruned by prefix.
DISCOVERY_PRUNE_DIRS = frozenset({
    ".git",
    *VENDORED_DIRS,
    FW_BUILD_DIR,
    TEST_BUILD_DIR,
    ROOT_BUILD_DIR,
    *ANALYZER_BUILD_DIRS,
})
DISCOVERY_PRUNE_PREFIXES = ("cmake-build-",)

# Directories `flash` and `monitor` never search for build output: version
# control and the vendored trees hold no binaries of ours. CLion's build
# trees are pruned by prefix, as in project discovery. Conventional build
# directories are *not* pruned here, because finding one is the point.
FLASH_PRUNE_DIRS = frozenset({".git", *VENDORED_DIRS})

# The CMake `project()` call (its name is the app binary's name) and the
# target line in `sdkconfig.defaults`.
_CMAKE_PROJECT_CALL = re.compile(
    r"^\s*project\s*\(\s*([^\s)#]+)", re.MULTILINE
)
_CMAKE_TARGET = re.compile(r'^\s*CONFIG_IDF_TARGET="([^"]+)"', re.MULTILINE)
# The target ESP-IDF records in the build tree's generated CMake cache.
_CMAKE_CACHE_TARGET = re.compile(r"^IDF_TARGET:[^=\n]*=(\S+)", re.MULTILINE)


def _read_text(path: Path) -> str | None:
    """The file's text, or None when it cannot be read. Pure."""
    try:
        return path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return None


def _project_target(directory: Path) -> str:
    """The ESP-IDF target a project builds for. Pure apart from reads.

    `sdkconfig.defaults` is what `idf.py` reads on a fresh clone, so it is
    authoritative; an existing `sdkconfig` is consulted only when the defaults
    name no target, so a stale generated file cannot override them. A project
    that names neither builds for the chip, like the firmware.
    """
    for name in ("sdkconfig.defaults", "sdkconfig"):
        text = _read_text(directory / name)
        if text is not None:
            match = _CMAKE_TARGET.search(text)
            if match:
                return match.group(1)
    return DEFAULT_TARGET


def _configured_target(build_dir: Path) -> str | None:
    """The target an existing build tree is configured for, or None. Pure.

    ESP-IDF writes the selected target into the build tree's `CMakeCache.txt`.
    A missing file or line means there is no usable configuration yet.
    """
    text = _read_text(build_dir / "CMakeCache.txt")
    if text is None:
        return None
    match = _CMAKE_CACHE_TARGET.search(text)
    return match.group(1) if match else None


def _needs_set_target(build_dir: Path, target: str) -> bool:
    """Whether `set-target` must run before building. Pure apart from reads.

    `set-target` deletes the build tree's ninja dependency log, so running it
    before every build recompiles every translation unit. A tree already
    configured for `target` needs only `build`.
    """
    return _configured_target(build_dir) != target


def _project_at(directory: Path) -> Project | None:
    """The ESP-IDF project rooted at `directory`, or None. Pure."""
    text = _read_text(directory / "CMakeLists.txt")
    if text is None or ESPIDF_PROJECT_MARKER not in text:
        return None
    match = _CMAKE_PROJECT_CALL.search(text)
    if match is None:
        return None
    return Project(directory, match.group(1), _project_target(directory))


def _discover_projects(directory: Path) -> list[Project]:
    """Every ESP-IDF project at or under `directory`, in path order. Pure.

    A project is a directory whose top-level CMakeLists.txt includes ESP-IDF's
    project.cmake (see `ESPIDF_PROJECT_MARKER`). Discovery stops at a project:
    its `main/` and `components/` directories belong to it rather than being
    projects of their own. Build output (normal and analyzer), `.git`, and the
    vendored third-party trees are never descended into.
    """
    directory = directory.resolve()
    projects: list[Project] = []
    for dirpath, dirnames, _ in os.walk(directory):
        path = Path(dirpath)
        dirnames[:] = sorted(
            name
            for name in dirnames
            if name not in DISCOVERY_PRUNE_DIRS
            and not name.startswith(DISCOVERY_PRUNE_PREFIXES)
        )
        project = _project_at(path)
        if project is not None:
            projects.append(project)
            dirnames[:] = []
    return projects


def _espidf_projects_under(
    directory: Path, root: Path = REPO_ROOT
) -> list[Project]:
    """Every ESP-IDF project at or under `directory`, in layer order.

    A thin wrapper over `_discover_projects` with the `(directory, root)`
    signature the selection helpers take. Discovery stays in path order; the
    projects are then sorted from the lowest platform layer to the highest.
    Pure.
    """
    return _ordered_by_layer(
        _discover_projects(directory),
        root,
        lambda project: project.directory,
    )


def _is_host_test_project(project: Project, root: Path = REPO_ROOT) -> bool:
    """Whether `project` is a host test suite rather than an application."""
    if project.target != "linux":
        return False
    try:
        relative = project.directory.resolve().relative_to(root.resolve())
    except ValueError:
        return False
    return bool(TEST_PROJECT_DIRS.intersection(relative.parts))


def _host_test_projects_under(
    directory: Path, root: Path = REPO_ROOT
) -> list[Project]:
    """Linux test projects at or under `directory`, in layer order."""
    projects = [
        project
        for project in _discover_projects(directory)
        if _is_host_test_project(project, root)
    ]
    return _ordered_by_layer(
        projects, root, lambda project: project.directory
    )


def _repo_relative(path: Path, root: Path = REPO_ROOT) -> str:
    """`path` relative to the repository root, POSIX-style. Pure."""
    try:
        return path.resolve().relative_to(root.resolve()).as_posix()
    except ValueError:
        return path.resolve().as_posix()


def _project_build_dir(project: Project) -> Path:
    """The build directory `build` writes for `project`. Pure."""
    name = TEST_BUILD_DIR if project.target == "linux" else FW_BUILD_DIR
    return project.directory / name


def _project_compile_db(project: Project) -> Path:
    """The compile database `build` writes for `project`. Pure."""
    return _project_build_dir(project) / "compile_commands.json"


def _project_elf(project: Project) -> Path:
    """The ELF `idf.py` links for `project`. Pure."""
    return _project_build_dir(project) / f"{project.name}.elf"


def _flash_binary_at(build_directory: Path) -> FlashBinary | None:
    """The flashable binary a build tree holds, or None. Pure apart from reads.

    ESP-IDF records the project name and target in the tree's
    `project_description.json`, and links the application as
    `<project name>.elf` beside it. A `linux` target is a host build, and an
    analyzer tree never links an application at all, so neither can be
    flashed. The bootloader's ELF is in `bootloader/`, not at the top level,
    so it is never mistaken for the application.
    """
    if build_directory.name in ANALYZER_BUILD_DIRS:
        return None
    description = _read_text(build_directory / "project_description.json")
    if description is None:
        return None
    try:
        metadata = json.loads(description)
    except ValueError:
        return None
    if not isinstance(metadata, dict):
        return None
    name = metadata.get("project_name")
    target = metadata.get("target")
    if not isinstance(name, str) or not isinstance(target, str):
        return None
    if target == "linux":
        return None
    elf = build_directory / f"{name}.elf"
    if not elf.is_file():
        return None
    return FlashBinary(
        build_directory.parent, build_directory, target, elf
    )


def _flash_binaries_under(directory: Path) -> list[FlashBinary]:
    """Every flashable binary at or under `directory`, in path order. Pure.

    A build tree is recognized by its `project_description.json` rather than
    by its name, so a renamed build directory still works. A tree that has
    one is not descended into: its `bootloader/` and generated sources are
    parts of the same image, not other applications.
    """
    binaries: list[FlashBinary] = []
    for dirpath, dirnames, _ in os.walk(directory.resolve()):
        path = Path(dirpath)
        dirnames[:] = sorted(
            name
            for name in dirnames
            if name not in FLASH_PRUNE_DIRS
            and not name.startswith(DISCOVERY_PRUNE_PREFIXES)
        )
        binary = _flash_binary_at(path)
        if binary is not None:
            binaries.append(binary)
            dirnames[:] = []
    return binaries


def _enclosing_project_root(
    directory: Path, root: Path = REPO_ROOT
) -> Path | None:
    """The ESP-IDF project at or above `directory`, or None. Pure.

    The climb in `_flash_selection` must not leave this project when there is
    one, so an unbuilt test project reports its own missing build tree
    instead of falling through to a sibling project's binary.
    """
    root = root.resolve()
    current = directory.resolve()
    while True:
        if _project_at(current) is not None:
            return current
        if current == root or root not in current.parents:
            return None
        current = current.parent


def _report_flash_ambiguity(
    binaries: list[FlashBinary], directory: Path, root: Path
) -> None:
    """Report several matches and how to pick one. Pure apart from print."""
    print(
        "More than one ESP32 binary was found at or under "
        f"'{_repo_relative(directory, root)}'; name one project or build "
        "directory:",
        file=sys.stderr,
    )
    for binary in binaries:
        print(
            f"  {_repo_relative(binary.build_directory, root)}",
            file=sys.stderr,
        )


def _flash_selection(
    directory: Path, root: Path = REPO_ROOT
) -> FlashBinary | None:
    """The one flashable binary `directory` selects, or None.

    The search is recursive at and under `directory`. With no match it climbs
    to the parent, so a caller in `mcgowan/src` selects the firmware, and
    stops at the enclosing ESP-IDF project (or at the repository root when
    the caller is outside a project). The climb prints each step, because
    the selected binary can be far above the caller. Zero matches and several
    matches select nothing and are reported. Pure apart from reads and the
    reports (testable).
    """
    root = root.resolve()
    current = directory.resolve()
    boundary = _enclosing_project_root(current, root)
    stop = boundary if boundary is not None else root
    while True:
        binaries = _flash_binaries_under(current)
        if len(binaries) > 1:
            _report_flash_ambiguity(binaries, current, root)
            return None
        if binaries:
            return binaries[0]
        if current == stop or current == current.parent:
            break
        if boundary is None and root not in current.parents:
            break
        parent = current.parent
        print(
            f"No ESP32 binary in '{_repo_relative(current, root)}'; "
            f"using its parent '{_repo_relative(parent, root)}'.",
            file=sys.stderr,
        )
        current = parent
    if boundary is not None:
        relative = _repo_relative(boundary, root)
        print(
            f"The ESP-IDF project '{relative}' has no ESP32 build tree; "
            f"run 'scripts/dev.py build {relative}' first.",
            file=sys.stderr,
        )
    else:
        print(
            "No ESP32 binary at or under "
            f"'{_repo_relative(root, root)}'.",
            file=sys.stderr,
        )
    return None


def _debug_port_at(entry: Path) -> DebugPort | None:
    """The `DebugPort` a `/dev/serial/by-id` entry names, or None. Pure.

    Resolving a dangling symlink still yields the tty path the device will
    have, so a device that vanished mid-scan is reported rather than hidden.
    """
    match = _DEBUG_BY_ID.match(entry.name)
    if match is None:
        return None
    return DebugPort(str(entry.resolve()), match.group(1), entry.name)


def _debug_ports(directory: Path = DEBUG_BY_ID_DIR) -> list[DebugPort]:
    """Every ESP32 USB-Serial/JTAG device under `directory`. Pure reads.

    The by-id tree holds one entry per interface, so a device with several is
    listed once, by its first entry. A missing directory is not an error: it
    simply means no debug device is plugged in.
    """
    try:
        entries = sorted(directory.iterdir())
    except OSError:
        return []
    ports: list[DebugPort] = []
    seen: set[str] = set()
    for entry in entries:
        port = _debug_port_at(entry)
        if port is None or port.serial in seen:
            continue
        seen.add(port.serial)
        ports.append(port)
    return ports


def _describe_debug_ports(ports: list[DebugPort]) -> str:
    """One indented line per debug device, for an error message. Pure."""
    return "\n".join(
        f"  {port.path}  (USB serial {port.serial})" for port in ports
    )


def _select_debug_port(
    requested: str | None,
    ports: list[DebugPort],
    env_name: str = DEBUG_PORT_ENV,
) -> tuple[DebugPort | None, str | None]:
    """Resolve the debug device, returning `(port, error)`. Pure.

    `requested` is `ESP32_DEBUG_PORT`; it may name the tty, the by-id entry,
    or the USB serial. Without it, a single device is selected. Both a
    missing device and an ambiguous one are errors rather than guesses: the
    message lists what was found so the value can be copied from it.
    """
    if not ports:
        return None, (
            "no ESP32 USB-Serial/JTAG device found; plug in the debug USB "
            f"port, or set {env_name} to a /dev/serial/by-id name"
        )
    if requested is None or not requested.strip():
        if len(ports) == 1:
            return ports[0], None
        return None, (
            f"{len(ports)} ESP32 USB-Serial/JTAG devices found; "
            f"set {env_name} to one of:\n{_describe_debug_ports(ports)}"
        )
    value = requested.strip()
    for port in ports:
        if value in (
            port.path,
            port.serial,
            port.by_id,
            f"{DEBUG_BY_ID_DIR}/{port.by_id}",
        ):
            return port, None
    return None, (
        f"{env_name}={value} is not an ESP32 USB-Serial/JTAG device; "
        f"found:\n{_describe_debug_ports(ports)}"
    )


def _debug_projects(
    directory: Path, root: Path = REPO_ROOT
) -> list[Project]:
    """The chip projects `debug` can drive at or under `directory`. Pure.

    Host (`linux`) projects have no target to debug, so they are skipped:
    `unit-tests/` then names exactly the on-target suite even though its
    linux sibling sits beside it.
    """
    return [
        project
        for project in _espidf_projects_under(directory, root)
        if project.target != "linux"
    ]


def _single_debug_project(
    projects: list[Project], directory: Path, root: Path = REPO_ROOT
) -> tuple[Project | None, str | None]:
    """The one project `debug` should use, returning `(project, error)`.

    Debugging needs one ELF, so an ambiguous selection is reported instead of
    guessed: the user names one of the listed directories. Pure.
    """
    if not projects:
        return None, (
            "no ESP-IDF project at or under "
            f"{_repo_relative(directory, root)}"
        )
    if len(projects) > 1:
        lines = "\n".join(
            f"  {_repo_relative(project.directory, root)}  "
            f"({project.name})"
            for project in projects
        )
        return None, (
            f"{len(projects)} ESP-IDF projects found; name one of:\n{lines}"
        )
    return projects[0], None


def _debug_directory(
    value: str | None,
    cwd: Path | None = None,
    root: Path = REPO_ROOT,
) -> tuple[Path | None, str | None]:
    """The repository directory `debug` operates in, returning `(path, error)`.

    `value` is the optional command-line directory; without it the caller's
    working directory is used, so `cd mcgowan && ../scripts/dev.py debug`
    debugs the firmware rather than the whole tree. The container hop would
    otherwise reset the working directory to `/project`, which is why the
    command resolves this on the host and passes the result along. Pure.
    """
    base = Path.cwd() if cwd is None else cwd
    path = (base if value is None else base / value).resolve()
    try:
        path.relative_to(root.resolve())
    except ValueError:
        return None, f"{path} is outside the repository ({root.resolve()})"
    return path, None


def _debug_gdb_tool(target: str) -> str:
    """The ESP-IDF gdb binary that can debug `target`. Pure."""
    if target.startswith(("esp32c", "esp32h", "esp32p")):
        return "riscv32-esp-elf-gdb"
    return f"xtensa-{target}-elf-gdb"


def _debug_openocd_command(target: str, serial: str) -> list[str]:
    """OpenOCD argv for the board's built-in USB-JTAG probe. Pure.

    `serial` is what `adapter serial` selects, so several boards can be
    plugged in at once without OpenOCD choosing the first one it finds.
    `gdb_memory_map disable` prevents OpenOCD from rejecting the gdb
    attach when its flash-map auto-probe fails on a freshly reset target.
    """
    return [
        "openocd",
        "-f", f"board/{target}-builtin.cfg",
        "-c", f"adapter serial {serial}",
        "-c", "gdb_memory_map disable",
    ]


def _debug_server_gdb_command(gdb: str, elf: Path) -> list[str]:
    """gdb's batch argv that runs the target to app_main and detaches. Pure.

    The breakpoint is temporary, which makes gdb install it as a hardware
    breakpoint. A software breakpoint would need the application's flash
    mapping, which does not exist yet right after reset. `detach` leaves the
    target halted at app_main, where an IDE can then take it over.
    """
    return [
        gdb, "-batch", str(elf),
        "-ex", "set confirm off",
        "-ex", f"target remote :{DEBUG_GDB_PORT}",
        "-ex", "monitor reset halt",
        "-ex", "thbreak app_main",
        "-ex", "continue",
        "-ex", "detach",
    ]


def _project_gdbinit(elf: Path) -> Path | None:
    """The gdb init script `build` writes beside `elf`, or None. Pure."""
    path = elf.parent / "gdbinit" / "gdbinit"
    return path if path.is_file() else None


def _debug_gdb_command(
    gdb: str, elf: Path, gdbinit: Path | None
) -> list[str]:
    """Interactive gdb argv that stops at app_main. Pure.

    The generated script loads the ROM, bootloader, and application symbols
    before connecting, so the session starts with names rather than bare
    addresses. An older build tree without it gets the same stop from `-ex`
    commands, just without the extra symbols.
    """
    if gdbinit is not None:
        return [gdb, "-x", str(gdbinit)]
    return [
        gdb, str(elf),
        "-ex", "set confirm off",
        "-ex", f"target remote :{DEBUG_GDB_PORT}",
        "-ex", "monitor reset halt",
        "-ex", "thbreak app_main",
        "-ex", "continue",
    ]


def _run_interactive_gdb(cmd: list[str]) -> int:
    """Run gdb in the foreground and return its exit status.

    OpenOCD runs in its own session, so a terminal Ctrl+C reaches only gdb,
    where it interrupts the target. dev.py ignores SIGINT while it waits: an
    unhandled KeyboardInterrupt would tear down the session it supervises.
    gdb is spawned before the handler changes so it does not inherit the
    ignored signal.
    """
    print(cmd)
    process = subprocess.Popen(cmd, env=_run_env(), cwd=REPO_ROOT)
    previous = signal.signal(signal.SIGINT, signal.SIG_IGN)
    try:
        return process.wait()
    finally:
        signal.signal(signal.SIGINT, previous)


def _port_is_listening(
    port: int, net_dir: Path = Path("/proc/net")
) -> bool:
    """Whether a TCP socket is listening on `port`. Pure apart from reads.

    Reading the kernel's socket table avoids opening the port just to probe
    it: a connection to OpenOCD's gdb port becomes a session, which the IDE
    then cannot use.
    """
    for name in ("tcp", "tcp6"):
        text = _read_text(net_dir / name)
        if text is None:
            continue
        for line in text.splitlines()[1:]:
            fields = line.split()
            if len(fields) < 4 or fields[3] != "0A":
                continue
            try:
                local = int(fields[1].rsplit(":", 1)[1], 16)
            except (IndexError, ValueError):
                continue
            if local == port:
                return True
    return False


def _stop_process(process: subprocess.Popen) -> None:
    """Terminate a child gently, then kill it if it ignores SIGTERM."""
    if process.poll() is not None:
        return
    process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()


def _serial_conflict_hint(port: str | None) -> str:
    """What to do when the serial port is already in use. Pure.

    esptool reports a busy port as a lock failure inside a CMake error, which
    does not say that a `dev.py` session is the other holder. The command
    that holds it matters, because each has a different way to end.
    """
    device = port or "the board's serial port"
    return (
        f"dev.py: if {device} was busy, another session is using it: "
        "quit gdb (quit or Ctrl+D) to end `debug`, press Ctrl+] to end "
        "`monitor`, or Ctrl+C to stop `debug --server`"
    )


def _wait_for_debug_server(
    process: subprocess.Popen,
    timeout: float = DEBUG_OPENOCD_TIMEOUT,
    port: int = DEBUG_GDB_PORT,
) -> bool:
    """Wait until `process` listens on `port`, it exits, or time runs out."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if _port_is_listening(port):
            return True
        if process.poll() is not None:
            return False
        time.sleep(0.1)
    return False


def _clion_databases(root: Path = REPO_ROOT) -> list[tuple[Project, Path]]:
    """Databases to merge, in precedence order, paired with their projects.

    Firmware first, then the other chip projects, then the linux projects in
    path order. Because the merge takes the first entry for a source (see
    `_merge_compilation_databases`), a file compiled by several projects keeps
    the ESP-IDF include paths and defines the chip build sees. Host-only
    test files still come from their linux project. Missing databases are
    omitted, so an unbuilt project cannot block the others.
    """
    projects = sorted(
        _discover_projects(root),
        key=lambda project: (
            project.directory != root / FIRMWARE_DIR,
            project.target == "linux",
            project.directory.as_posix(),
        ),
    )
    return [
        (project, database)
        for project in projects
        if (database := _project_compile_db(project)).is_file()
    ]


def _merge_compilation_databases(databases: list[Path]) -> list[dict]:
    """One entry per source file, from the first database that lists it.

    Each entry is copied verbatim: the subprojects record container-absolute
    paths (`/project/...`, `/opt/esp/...`), which is what CLion needs when its
    backend runs inside the dev container.
    """
    entries: list[dict] = []
    seen: set[str] = set()
    for database in databases:
        for entry in json.loads(database.read_text()):
            source = entry["file"]
            if source in seen:
                continue
            seen.add(source)
            entries.append(entry)
    return entries


def _write_compilation_database(
    entries: list[dict], destination: Path
) -> None:
    """Write `entries` as JSON, replacing `destination` atomically.

    CLion may reload the file while it is being regenerated, so the JSON is
    written to a sibling temp file and renamed into place only once complete.
    """
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(
        mode="w",
        encoding="utf-8",
        dir=destination.parent,
        prefix=f".{destination.name}.",
        suffix=".tmp",
        delete=False,
    ) as handle:
        temporary = Path(handle.name)
        try:
            json.dump(entries, handle, indent=2)
            handle.write("\n")
        except BaseException:
            temporary.unlink(missing_ok=True)
            raise
    os.replace(temporary, destination)


# The firmware app binary (named after the mcgowan project).
FW_BINARY = "mcgowan.bin"

# Host-side unit tests for this script and the other host tools (stdlib
# `unittest`), run by `scripts/dev.py self-check`.
SELF_CHECK_MODULES = (
    "scripts.test_dev",
    "scripts.test_donny",
    "scripts.test_on_target_driver",
    "scripts.test_pre_push_hook",
)

# Source extensions clang-tidy analyzes. The compile database lists every
# translation unit, including the generated C/assembly ESP-IDF compiles; only
# C++ sources are ours to check.
TIDY_EXTENSIONS = (".cpp", ".cc", ".cxx")

# A named header is analyzed too, using the flags of a matching translation
# unit (see `_tidy_entry_for_file`). Headers are not selected from databases
# for directory scopes, so they stay separate from `TIDY_EXTENSIONS`.
TIDY_HEADER_EXTENSIONS = (".hpp", ".hh", ".hxx", ".h")
TIDY_FILE_EXTENSIONS = TIDY_EXTENSIONS + TIDY_HEADER_EXTENSIONS

# Characters that make an argument a glob rather than a literal path. The
# shell usually expands these first; quoting them leaves the expansion to
# `_expand_path_scopes`, so both spellings work.
GLOB_MAGIC = frozenset("*?[")

# Build directories that hold the compile databases `build` writes. A
# directory-scoped `clang-tidy` (`clang-tidy components/`) reads databases
# under these names only, so CLion's `cmake-build-*` trees and stale copies of
# an old build are never consulted.
TIDY_BUILD_DIRS = (FW_BUILD_DIR, TEST_BUILD_DIR)

# GCC driver flags clang's driver rejects outright, or accepts only to warn
# "argument unused" (which `--warnings-as-errors` would turn into a failure).
# ESP-IDF passes them to the xtensa GCC for code-size reasons; they are
# meaningless to clang-tidy, which only parses (never code-generates).
TIDY_DROP_FLAGS = frozenset({
    "-c",
    "-fanalyzer",
    "-fno-jump-tables",
    "-fno-shrink-wrap",
    "-fno-test-coverage",
    "-fno-tree-switch-conversion",
    "-freorder-blocks",
    "-fstrict-volatile-bitfields",
    "-mlongcalls",
    "-mno-target-align",
})

# GCC flags whose *value* is the following argv element (`-o out.o`,
# `-MF dep.d`). Either form is dropped, together with its value.
TIDY_DROP_FLAGS_WITH_VALUE = frozenset({"-o", "-MF", "-MT", "-MQ"})

# GCC flags whose value is glued on with `=` (`-fmacro-prefix-map=a=b`).
TIDY_DROP_FLAG_PREFIXES = (
    "-ffile-prefix-map=",
    "-fdebug-prefix-map=",
    "-fdiagnostics-color",
    "-fmacro-prefix-map=",
    "-specs=",
    # The `-Wno-error=` and `-Wno-` companions to `-fanalyzer` name warnings
    # clang does not have, so clang would reject them as unknown options.
    "-Wno-error=analyzer-",
    "-Wno-analyzer-",
)


# The image (and, for the pinned image, docker-compose.yml) provides this
# marker file. A file rather than an environment variable, because sshd
# starts a session without the container's environment, which made a build
# over SSH look like a host build.
DEV_CONTAINER_MARKER = "/etc/esp32-sensors-dev-container"


def is_in_container():
    """True when this process runs inside the dev container."""
    return Path(DEV_CONTAINER_MARKER).exists()


def split_list(items, max_size):
    # Step through the list from 0 to n, skipping by max_size each time
    return [items[i:i + max_size] for i in range(0, len(items), max_size)]


def _source_file_command(roots: tuple[str, ...] = ROOTS) -> list[str]:
    """The `git ls-files` argv that enumerates the sources to format. Pure.

    `--cached` lists the files in the index (the tracked ones) and `--others`
    adds the files that exist in the working tree but are not tracked yet.
    Both are needed: enumerating only `--cached` meant a brand-new source that
    had not been `git add`ed was silently skipped by `format`, so the file
    stayed unformatted while `format-check-staged` (which runs on the staged
    content by definition) reported it. `format` must see every source under
    `ROOTS` that exists on disk, tracked or not.

    `--exclude-standard` applies `.gitignore`, so build trees and other
    generated output are still never formatted even though they are untracked.

    The pathspec is scoped to `roots` rather than the whole repository, so the
    caller controls the tree; `_select_sources` additionally drops
    `third_party/` (vendored, must stay byte-identical) even when a pathspec
    such as `.` covers it.
    """
    return [
        "git", "ls-files",
        "--cached", "--others", "--exclude-standard",
        "--", *roots,
    ]


def _select_sources(paths: list[str], root: Path = REPO_ROOT) -> list[str]:
    """Filter `paths` down to the C/C++ sources that exist on disk. Pure.

    Keeps only the `EXTENSIONS` suffixes (git lists every file type) and drops
    paths that are not regular files: a tracked file that has been deleted is
    still in the index, and clang-format cannot read it. Duplicates cannot
    arise — `git ls-files` prints each path once even when it is both cached
    and untracked — but the result is sorted for a stable, reviewable order.
    """
    return sorted({
        path
        for path in paths
        if path.endswith(EXTENSIONS)
        and not _is_vendored_path(path)
        and (root / path).is_file()
    })


def source_files(scopes: list[Path] | None = None) -> list[str]:
    """Every C/C++ source under `scopes`, tracked or untracked.

    This is the file list the `format` commands operate on. With no `scopes`
    the historical `ROOTS` trees are scanned; otherwise each scope is a
    `git ls-files` pathspec (repo-relative), so a directory covers everything
    below it, a file limits the run to that file, and the repository root
    covers everything. Vendored trees are always filtered out. It includes
    files that have not been `git add`ed yet, so formatting a new source does
    not depend on staging it first; ignored files (build output) are still
    excluded by `--exclude-standard`. The result is in platform-layer order,
    lowest first, so `format` visits sources in dependency order.
    """
    roots = (
        tuple(_repo_relative(scope) for scope in scopes)
        if scopes else ROOTS
    )
    try:
        result = subprocess.run(
            _source_file_command(roots),
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=True,
        )
    except subprocess.CalledProcessError as e:
        print(
            f"Git command failed with exit code {e.returncode}",
            file=sys.stderr,
        )
        print(f"Error output: {e.stderr}", file=sys.stderr)
        raise
    except FileNotFoundError:
        print(
            "Error: 'git' command-line tool not found on this system.",
            file=sys.stderr,
        )
        raise

    return _ordered_by_layer(_select_sources(result.stdout.splitlines()))


def _cxx_sources_under(
    directory: Path, root: Path = REPO_ROOT
) -> list[str]:
    """Every C/C++ source at or under `directory`, in path order.

    The `format`/`format-check`/`clang-tidy` notion of "this directory can run
    the command": a directory with no source has nothing for those commands to
    do, so the selection climbs to a parent that has some (see
    `_escalated_scopes`). `root` is unused; it keeps the
    `(directory, root)` signature the selection helpers take. Nearly pure
    (it shells out to git, like `source_files`).
    """
    return source_files([directory])


def _is_vendored_path(path: str) -> bool:
    """True when repo-relative `path` lives under a vendored tree. Pure.

    String-based rather than `Path`-based so it can be used while filtering
    before touching the filesystem; a top-level match only, so a directory
    *named* `third_party` deeper in the tree is not accidentally exempt.
    """
    return any(
        path == vendored or path.startswith(f"{vendored}/")
        for vendored in VENDORED_DIRS
    )


def _select_python_sources(
    paths: list[str], root: Path = REPO_ROOT
) -> list[str]:
    """Filter `paths` down to the Python files to lint. Pure.

    A path counts when it ends in `.py` **or** its first line is a Python
    shebang. The shebang half is what picks up `.githooks/pre-commit`, which is
    Python with no extension; it is the one place this check looks past the
    file name, and it costs a single small read per candidate.

    Vendored trees are dropped (`_is_vendored_path`) and paths that are not
    regular files are skipped: git still lists a tracked file that has been
    deleted, and pycodestyle cannot read it. The result is sorted for a stable,
    reviewable order. Pure except for reading first lines, and `root` is a
    parameter so it can be exercised against a scratch tree.
    """
    selected = set()
    for path in paths:
        if _is_vendored_path(path) or not (root / path).is_file():
            continue
        if path.endswith(PYTHON_EXTENSIONS):
            selected.add(path)
            continue
        with open(root / path, "rb") as handle:
            first_line = handle.readline()
        if PYTHON_SHEBANG.match(first_line):
            selected.add(path)
    return sorted(selected)


def python_sources() -> list[str]:
    """Every Python source in the repository, tracked or untracked.

    Repository-wide on purpose: see `PYTHON_EXTENSIONS`. It reuses
    `_source_file_command` with the repository root as the only pathspec, so
    the same `--cached --others --exclude-standard` semantics apply — a new
    file that has not been `git add`ed is still checked, and build output that
    `.gitignore` covers is not.
    """
    result = subprocess.run(
        _source_file_command(roots=(".",)),
        cwd=REPO_ROOT,
        capture_output=True,
        text=True,
        check=True,
    )
    return _select_python_sources(result.stdout.splitlines())


def _pycodestyle_command(files: list[str]) -> list[str]:
    """The `pycodestyle` argv for `files`. Pure (testable).

    `python3 -m pycodestyle` rather than the console script, so the checker is
    the one belonging to the interpreter that runs in the container (the
    ESP-IDF venv) even if PATH is odd — e.g. through a login shell.
    """
    return ["python3", "-m", "pycodestyle", *PYCODESTYLE_ARGS, *files]


def cmd_pycodestyle() -> int:
    """Python style check (pycodestyle, PEP 8) over the repository's Python.

    Covers `scripts/dev.py`, `scripts/test_dev.py`, and any Python shebang
    script; `third_party/` is excluded. pycodestyle's defaults are enforced
    (79 columns), so the result matches a bare `pycodestyle` run.
    """
    change_to_container()

    files = python_sources()
    if not files:
        print("pycodestyle: no Python sources to check", file=sys.stderr)
        return 1
    if not _quiet():
        print(f"pycodestyle: checking {len(files)} Python sources")
    started = time.monotonic()
    rc = run_task(
        _pycodestyle_command(files), "pycodestyle", _filter_all
    )
    if rc != 0:
        return rc
    _report_success(
        "pycodestyle", _plural(len(files), "source"),
        time.monotonic() - started,
    )
    return 0


def _run_env() -> dict[str, str]:
    """The environment every child command gets (the caller's, plus ids)."""
    env = os.environ.copy()
    env["UID"] = str(os.getuid())
    env["GID"] = str(os.getgid())
    return env


def run(
    cmd: list[str],
    cwd: Path | str = REPO_ROOT,
    echo: bool = True,
    timeout: float | None = None,
) -> int:
    """Run a command in `cwd` (default: repo root), inheriting stdio."""

    if echo:
        print(cmd)
    try:
        return subprocess.run(
            cmd, env=_run_env(), cwd=cwd, timeout=timeout
        ).returncode
    except subprocess.TimeoutExpired:
        print(f"{cmd[0]}: timed out after {timeout:g}s", file=sys.stderr)
        return 124


# --- The output contract ---------------------------------------------------
#
# An interactive caller keeps live output with the command echoed, exactly as
# before. A non-interactive caller (an agent, a pipe, CI) gets one summary line
# on success and only the failing unit's material on failure, so its context is
# spent on the failure rather than on the files that built. A long quiet
# command ticks a heartbeat, so a slow build never looks hung. See
# `scripts/AGENTS.md`.

# The host copy of dev.py decides the mode and passes this to the container
# copy: `docker compose run` gets no `--tty`, so the container's own `isatty`
# would always say "not a terminal" and a human's build would go quiet.
OUTPUT_ENV = "DEV_OUTPUT"
QUIET_ENV = "DEV_QUIET"
VERBOSE_ENV = "DEV_VERBOSE"

# Seconds between heartbeat lines on stderr. One line per 30 s costs about 30
# lines for a 15-minute build and still shows a stall quickly.
HEARTBEAT_SECONDS = 30.0

# Lines of captured output shown when no tool failure marker is recognised.
FAILURE_TAIL_LINES = 40

# The mode resolved by `main`. Default live, so importing dev.py (the tests do)
# behaves like an interactive caller until a command opts in.
_QUIET = False


def _truthy(value: str | None) -> bool:
    """Whether an environment value means "on". Pure (testable)."""
    return value is not None and value.strip().lower() not in (
        "", "0", "false", "no", "off",
    )


def _resolve_quiet(
    forwarded: str | None,
    force_quiet: bool,
    force_verbose: bool,
    env: Mapping[str, str],
    stdout_tty: bool,
    stderr_tty: bool,
) -> bool:
    """Whether this run is quiet. Pure (testable).

    `forwarded` is the host copy's decision, which wins over everything the
    container copy could work out for itself. Otherwise flags beat environment
    variables, and both beat the default: quiet unless both streams are a
    terminal.
    """
    if forwarded in ("quiet", "live"):
        return forwarded == "quiet"
    if force_quiet:
        return True
    if force_verbose:
        return False
    if _truthy(env.get(QUIET_ENV)):
        return True
    if _truthy(env.get(VERBOSE_ENV)):
        return False
    return not (stdout_tty and stderr_tty)


def _set_quiet(quiet: bool) -> None:
    """Select the output mode for this process."""
    global _QUIET
    _QUIET = quiet


def _quiet() -> bool:
    """Whether this process is in quiet mode."""
    return _QUIET


def _forwarded_output() -> str:
    """The `DEV_OUTPUT` value handed to the container copy."""
    return "quiet" if _QUIET else "live"


def _format_duration(seconds: float) -> str:
    """A compact duration: `34s`, `14:32`, `1:02:03`. Pure (testable)."""
    total = int(round(seconds))
    hours, rest = divmod(total, 3600)
    minutes, secs = divmod(rest, 60)
    if hours:
        return f"{hours}:{minutes:02d}:{secs:02d}"
    if minutes:
        return f"{minutes}:{secs:02d}"
    return f"{secs}s"


def _heartbeat_line(
    label: str, elapsed: float, last: str, width: int = 100
) -> str:
    """The stderr liveness line for a long quiet command. Pure (testable).

    `last` is the most recent captured output line, so the heartbeat shows what
    the command is doing and, by not changing, that it has stalled.
    """
    activity = last.strip() or "(waiting for output)"
    if len(activity) > width:
        activity = activity[: width - 3] + "..."
    return f"{label}: {_format_duration(elapsed)} elapsed, last: {activity}"


def _capture(
    cmd: list[str], label: str, cwd: Path | str = REPO_ROOT
) -> tuple[int, list[str]]:
    """Run `cmd`, capturing merged stdout/stderr and ticking a heartbeat.

    A reader thread feeds a queue so the main thread can time out every
    `HEARTBEAT_SECONDS` and print the heartbeat without ever blocking on a
    quiet compiler. Merging stderr into stdout keeps the captured stream in the
    same order the caller would have seen it.
    """
    proc = subprocess.Popen(
        cmd,
        cwd=cwd,
        env=_run_env(),
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
    )
    assert proc.stdout is not None
    pending: queue.Queue[str | None] = queue.Queue()

    def pump() -> None:
        for line in proc.stdout:  # type: ignore[union-attr]
            pending.put(line)
        pending.put(None)

    reader = threading.Thread(target=pump, daemon=True)
    reader.start()
    started = time.monotonic()
    lines: list[str] = []
    last = ""
    while True:
        try:
            line = pending.get(timeout=HEARTBEAT_SECONDS)
        except queue.Empty:
            print(
                _heartbeat_line(label, time.monotonic() - started, last),
                file=sys.stderr,
                flush=True,
            )
            continue
        if line is None:
            break
        text = line.rstrip("\n")
        lines.append(text)
        if text.strip():
            last = text
    reader.join()
    proc.stdout.close()
    return proc.wait(), lines


def _tail_of(lines: list[str]) -> list[str]:
    """The last `FAILURE_TAIL_LINES` of an unrecognised stream. Pure.

    Used when a tool fails without printing a marker we understand (a crash,
    an abort): dropping everything would leave the caller with only a header.
    """
    if not lines:
        return []
    tail = lines[-FAILURE_TAIL_LINES:]
    return [f"(no failure marker; last {len(tail)} line(s))", *tail]


def _filter_ninja_failure(lines: list[str]) -> list[str]:
    """The failing unit's material from a captured ninja/CMake run.

    Ninja prints each successful compile before the one that failed, then a
    `FAILED:` block holding that command and its diagnostics. Everything from
    the first marker to the end is the failure; the successful compiles above
    it are dropped. CMake configure errors have no `FAILED:` block, so `CMake
    Error` and `ninja: error` are markers too. A stream with no marker keeps
    its tail rather than vanishing. Pure (testable).
    """
    for index, line in enumerate(lines):
        stripped = line.lstrip()
        if (
            stripped.startswith("FAILED:")
            or stripped.startswith("ninja: error")
            or "CMake Error" in line
        ):
            return lines[index:]
    return _tail_of(lines)


def _filter_all(lines: list[str]) -> list[str]:
    """Keep a tool's whole report when it only prints findings. Pure."""
    return lines


_TIDY_DIAGNOSTIC = re.compile(
    r"^(?:.*?:\d+:\d+: )?(?:fatal error|error|warning|note): "
)


def _is_tidy_diagnostic(line: str) -> bool:
    """Whether a captured `run-clang-tidy` line reports a finding. Pure.

    `run-clang-tidy` interleaves worker progress (`[ 12/104][0.8s] ...`), each
    worker's replayed compiler argv, `N warnings generated` counters and, for
    findings, `file:line:col: warning|error: ...` lines plus `note: Fix-its`.
    Only the findings name a file and a severity, so they are what survives.
    """
    stripped = line.strip()
    if not stripped:
        return False
    if stripped.startswith("Error while processing "):
        return True
    return _TIDY_DIAGNOSTIC.match(stripped) is not None


def _filter_tidy_failure(lines: list[str]) -> list[str]:
    """Only clang-tidy's findings from a failed run. Pure (testable).

    Findings are the fix: dropping progress and the replayed compiler commands
    leaves the diagnostics that name a file, a line and a check. If nothing
    matches (the runner itself failed, e.g. a bad compile database), the tail
    of the output is kept instead.
    """
    kept = [line for line in lines if _is_tidy_diagnostic(line)]
    return kept or _tail_of(lines)


_UNITY_FAILURE = re.compile(r":FAIL(?::|$)")
_UNITY_SUMMARY = re.compile(r"\d+ Tests \d+ Failures")


def _filter_unity_failure(lines: list[str]) -> list[str]:
    """Only the failing assertions from a captured Unity suite. Pure.

    Unity prints one line per test, ending in `:PASS`, `:FAIL` or `:IGNORE`.
    A green suite is a wall of `PASS` lines; a red one is the `:FAIL` lines
    plus the `N Tests N Failures N Ignored` summary. A suite that died before
    asserting (abort, crash, missing board) has neither, so its tail is kept
    rather than leaving only the header.
    """
    kept = [
        line
        for line in lines
        if _UNITY_FAILURE.search(line)
        or _UNITY_SUMMARY.search(line)
        or line.strip() == "FAIL"
    ]
    return kept or _tail_of(lines)


_UNITTEST_FAILURE = re.compile(r"^(?:FAIL|ERROR): ")
_UNITTEST_COUNT = re.compile(r"^Ran (\d+) tests? in ")


def _filter_unittest_failure(lines: list[str]) -> list[str]:
    """Only the failing tests and their tracebacks. Pure (testable).

    `unittest` prints a progress line per test and then, after a rule, one
    `FAIL: test_x (module.Class)` or `ERROR: ...` block per failure with its
    traceback, ending in `Ran N tests` and a `FAILED (...)` summary. Everything
    from the first block onwards is the failure; the progress lines above it
    are dropped. A runner that dies before reporting has no block, so its tail
    is kept.
    """
    for index, line in enumerate(lines):
        if _UNITTEST_FAILURE.match(line):
            return lines[index:]
    return _tail_of(lines)


def _unittest_count(lines: list[str]) -> str:
    """The `N tests` detail of a `self-check` summary. Pure (testable)."""
    for line in reversed(lines):
        match = _UNITTEST_COUNT.match(line)
        if match is not None:
            return _plural(int(match.group(1)), "test")
    return "tests"


def _report_failure(
    label: str,
    returncode: int,
    lines: list[str],
    failure_filter: Callable[[list[str]], list[str]],
) -> None:
    """Print a failed command's context and its filtered output."""
    print(f"{label}: failed (exit {returncode})", file=sys.stderr)
    for line in failure_filter(lines):
        print(line, file=sys.stderr)


def _report_success(label: str, detail: str, seconds: float) -> None:
    """Print the one success line, in quiet mode only.

    A live run already showed everything, so adding a summary would be a change
    to the output humans know.
    """
    if not _QUIET:
        return
    print(f"{label}: ok ({detail}, {_format_duration(seconds)})")


def run_task(
    cmd: list[str],
    label: str,
    failure_filter: Callable[[list[str]], list[str]] = _filter_ninja_failure,
    cwd: Path | str = REPO_ROOT,
) -> int:
    """Run one command under the output contract.

    Live mode is `run()` unchanged. Quiet mode captures the command, ticks a
    heartbeat, prints nothing when it succeeds (the caller prints the summary
    for the whole task) and prints only the failure material when it does not.
    `label` names the command in heartbeats and failure headers.
    """
    if not _QUIET:
        return run(cmd, cwd=cwd)
    returncode, lines = _capture(cmd, label, cwd)
    if returncode != 0:
        _report_failure(label, returncode, lines, failure_filter)
    return returncode


def _container_user() -> str:
    """The `--user` value for the dev container: this process's uid/gid.

    The container runs as the *calling* user, so every file it writes into the
    bind-mounted project is owned by that user on the host. That is the whole
    point: no chown, no root, no user-namespace remapping (a bind mount does
    not translate uids, so the uid the container runs as is the uid the host
    sees on the resulting files).

    On CI the runner's uid is 1001, not the image's 1000, which has no passwd
    entry in the image — see `_container_environment`.
    """
    return f"{os.getuid()}:{os.getgid()}"


def _container_home(container_user: str) -> str:
    """The `$HOME` the container has when running as `container_user`. Pure.

    The image's own user (uid 1000) owns `/home/dev`; any other uid has no
    passwd entry, so `$HOME` would resolve to `/` and everything that caches
    there would fail. `_container_environment` pins it to `/tmp` for those
    uids, and both locations are prepared (and bind-mounted) by the image and
    `docker-compose.yml`, so a path built from this answer always exists.
    """
    if int(container_user.partition(":")[0]) == CONTAINER_UID:
        return "/home/dev"
    return "/tmp"


def _container_environment(container_user: str) -> list[str]:
    """`compose run -e` flags giving `container_user` a usable `HOME`. Pure.

    A uid with no passwd entry in the image (any host user other than 1000,
    e.g. GitHub's runner at 1001) resolves `$HOME` to `/`, so tools that cache
    in `$HOME` fail: ccache reports "ccache: error: Permission denied" and the
    build dies. Point `HOME` (and thus ccache's cache) at world-writable `/tmp`
    for such users, which needs no root and no image change.

    The image's own user (uid 1000) owns `/home/dev`, so it is left alone and
    keeps the persisted cache volume mounted there.
    """
    if int(container_user.partition(":")[0]) == CONTAINER_UID:
        return []
    home = _container_home(container_user)
    return [
        "-e", f"HOME={home}",
        "-e", f"CCACHE_DIR={home}/{HOME_CACHE_DIR}",
    ]


def _vscode_server_host_dir(home: Path | None = None) -> Path:
    """The host directory bind-mounted as the container's `~/.vscode-server`.

    Pure. `docker-compose.yml` mounts it at the image user's home; the cache
    is private to the host user, so it is not offered to a uid whose container
    `$HOME` is `/tmp` (see `_container_home`).
    """
    return (home or Path.home()) / VSCODE_SERVER_CACHE


def _ensure_vscode_server_host_dir(home: Path | None = None) -> Path | None:
    """Create the VS Code server cache with the caller's ownership.

    Docker creates a missing bind-mount source as `root:root`, which the
    container user (the caller's uid) cannot write, so the directory has to
    exist before the container starts. A directory that is not writable — for
    example one an earlier container let Docker create — is reported instead
    of failing later as a VS Code install error. Returns the directory, or
    None when it is unusable; a caller still starts the container, because the
    cache is an optimisation and must never block a build.
    """
    path = _vscode_server_host_dir(home)
    try:
        path.mkdir(parents=True, exist_ok=True)
    except OSError as error:
        print(f"warning: {path}: {error}", file=sys.stderr)
        return None
    if not os.access(path, os.W_OK | os.X_OK):
        print(
            f"warning: {path} is not writable by uid {os.getuid()}; VS Code "
            "cannot install its server there. Fix it with `sudo chown -R "
            f"{os.getuid()}:{os.getgid()} {path}`.",
            file=sys.stderr,
        )
        return None
    return path


def _clasp_credentials_host_path(home: Path | None = None) -> Path:
    """Where the host keeps the `clasp` token the container reads.

    Mirrors `_vscode_server_host_dir`: the token lives under the caller's
    cache, not in the repository, and `docker-compose.yml` binds it to
    `/home/dev/.clasprc.json`, where `clasp` expects it.
    """
    return (home or Path.home()) / CLASP_CREDENTIALS


def _ensure_clasp_credentials_file(home: Path | None = None) -> Path | None:
    """Create the `clasp` token file so Docker does not create a directory.

    A missing bind-mount source is created by Docker as a root-owned
    directory, and `clasp` would then fail to write its token into it. An
    empty JSON object is enough for clasp to treat the file as "not logged
    in". An existing file is left alone, because it holds the token. Returns
    the path, or None when it cannot be created.
    """
    path = _clasp_credentials_host_path(home)
    if path.exists():
        return path
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("{}\n", encoding="utf-8")
        path.chmod(0o600)
    except OSError as error:
        print(f"warning: {path}: {error}", file=sys.stderr)
        return None
    return path


def compose_run(args: list[str]) -> int:
    """Run a command inside the `dev` service defined by docker-compose.yml.

    The service is created on demand and removed afterwards (--rm), matching
    the documented `docker compose run --rm dev <cmd>` workflow. The container
    runs as the calling user (see `_container_user`) with a writable `HOME`
    (see `_container_environment`).

    In quiet mode the image's entrypoint is bypassed: `/opt/esp/entrypoint.sh`
    sources `export.sh` before any command runs, and that script prints about
    eighteen banner lines (`Setting IDF_PATH...`, `Done! You can now
    compile...`) on both streams. `dev.py` cannot suppress output printed
    before it starts, so the override sources the same environment with its
    output discarded and then execs the command. `--progress quiet` drops the
    `Container ... Creating/Created` lines compose itself prints. The image's
    entrypoint only does this sourcing plus `IDF_GIT_SAFE_DIR`, so nothing else
    is lost for an ephemeral `run --rm` container.
    """
    _ensure_vscode_server_host_dir()
    _ensure_clasp_credentials_file()
    container_user = _container_user()
    command = ["docker", "compose", "-f", "docker/docker-compose.yml"]
    if _QUIET:
        command.extend(("--progress", "quiet"))
    command.extend((
        "run",
        "--user", container_user,
        *_container_environment(container_user),
        "-e", f"{OUTPUT_ENV}={_forwarded_output()}",
        "--rm",
    ))
    if _QUIET:
        command.extend(("--entrypoint", "/bin/bash"))
    command.append("dev")
    if _QUIET:
        command.extend((
            "-c",
            '. "$IDF_PATH/export.sh" >/dev/null 2>&1; exec "$@"',
            "sh",
        ))
    command.extend(args)
    # The container copy owns the output contract: it captures the real work
    # and prints the summary or failure. Capturing here as well would nest two
    # heartbeats, so only the command echo is suppressed.
    return run(command, echo=not _QUIET)


def change_to_container(trailing: list[str] | None = None):
    """If we are not in the container, then
       reexecute dev.py command in the container.

       Otherwise do noting.

       `trailing` replaces the arguments that follow the script path, so a
       command can pass normalized values (such as container paths) instead of
       the command line the user typed. With no arguments the current
       `sys.argv` is re-run verbatim.
    """
    if not is_in_container():
        arguments = sys.argv if trailing is None else [sys.argv[0], *trailing]
        rc = compose_run(arguments)
        sys.exit(rc)


def git(*args: str) -> subprocess.CompletedProcess:
    """Run git in the repo root and capture output."""
    return subprocess.run(
        ("git", *args),
        cwd=REPO_ROOT,
        check=True,
        capture_output=True,
        text=True,
    )


def _git_result(*args: str) -> subprocess.CompletedProcess:
    """Run git in the repo root and capture output without raising."""
    return subprocess.run(
        ("git", *args),
        cwd=REPO_ROOT,
        capture_output=True,
        text=True,
    )


class StaleBranch(NamedTuple):
    """A branch that can be removed on the sides named by the flags."""

    name: str
    local: bool
    remote: bool


def _stale_branches(
    local_tips: Mapping[str, str],
    remote_tips: Mapping[str, str],
    merged: Callable[[str], bool],
    protected: Iterable[str] = (),
    current: str | None = None,
) -> tuple[list[StaleBranch], list[str]]:
    """Branches safe to delete, plus the mismatches to explain.

    A name present on both sides with different tips is skipped before the
    merge test: deleting either side could destroy commits the other side
    does not have. A name present on one side is judged by that side alone,
    because the other side may already have been deleted. `protected` and
    `current` are never returned. The result is sorted by name so the list a
    user confirms is deterministic. Pure (testable).
    """
    protected_names = set(protected)
    stale: list[StaleBranch] = []
    mismatches: list[str] = []
    for name in sorted(set(local_tips) | set(remote_tips)):
        if name in protected_names or name == current:
            continue
        local_tip = local_tips.get(name)
        remote_tip = remote_tips.get(name)
        if local_tip and remote_tip and local_tip != remote_tip:
            mismatches.append(
                f"{name}: local {local_tip[:12]} and "
                f"origin {remote_tip[:12]}"
            )
            continue
        tip = local_tip or remote_tip
        assert tip is not None, name
        if merged(tip):
            stale.append(StaleBranch(
                name, local_tip is not None, remote_tip is not None
            ))
    return stale, mismatches


def _fetch_origin() -> bool:
    """Fetch and prune origin, reporting why the network step failed."""
    result = _git_result("fetch", "--prune", VERSION_REMOTE)
    if result.returncode == 0:
        return True
    print(
        f"stale-branches: `git fetch --prune {VERSION_REMOTE}` failed.",
        file=sys.stderr,
    )
    if result.stderr.strip():
        print(result.stderr.rstrip(), file=sys.stderr)
    return False


def _version_branch_tips() -> tuple[str, str] | None:
    """The local and origin tips of the protected branch, or None."""
    local = _git_result(
        "rev-parse", "--verify", "--quiet", VERSION_BRANCH
    )
    remote = _git_result(
        "rev-parse", "--verify", "--quiet",
        f"{VERSION_REMOTE}/{VERSION_BRANCH}",
    )
    if local.returncode != 0 or remote.returncode != 0:
        missing = [
            name for name, result in (
                (VERSION_BRANCH, local),
                (f"{VERSION_REMOTE}/{VERSION_BRANCH}", remote),
            )
            if result.returncode != 0
        ]
        print(
            "stale-branches: cannot find "
            + " or ".join(f"'{name}'" for name in missing)
            + f"; fetch {VERSION_REMOTE} and make sure both exist.",
            file=sys.stderr,
        )
        return None
    return local.stdout.strip(), remote.stdout.strip()


def _drift_lines(ahead: int, behind: int) -> list[str]:
    """Describe how local v0.1 differs from its origin counterpart. Pure."""
    if ahead and behind:
        return [
            f"local {VERSION_BRANCH} is {ahead} commit(s) ahead and "
            f"{behind} behind {VERSION_REMOTE}/{VERSION_BRANCH}"
        ]
    if ahead:
        return [
            f"local {VERSION_BRANCH} is {ahead} commit(s) ahead of "
            f"{VERSION_REMOTE}/{VERSION_BRANCH}"
        ]
    if behind:
        return [
            f"local {VERSION_BRANCH} is {behind} commit(s) behind "
            f"{VERSION_REMOTE}/{VERSION_BRANCH}"
        ]
    return []


def _version_drift(local: str, remote: str) -> list[str] | None:
    """How the two protected-branch tips differ, or None when comparable."""
    result = _git_result(
        "rev-list", "--left-right", "--count", f"{local}...{remote}"
    )
    if result.returncode != 0:
        print(
            "stale-branches: cannot compare "
            f"{VERSION_BRANCH} with {VERSION_REMOTE}/{VERSION_BRANCH}.",
            file=sys.stderr,
        )
        return None
    try:
        ahead, behind = (int(value) for value in result.stdout.split())
    except ValueError:
        print(
            "stale-branches: unexpected `git rev-list` output: "
            f"{result.stdout.strip()!r}",
            file=sys.stderr,
        )
        return None
    return _drift_lines(ahead, behind)


def _branch_tips(ref: str, strip: str = "") -> dict[str, str] | None:
    """Branch names and tips under `ref`, with `strip` removed from names."""
    result = _git_result(
        "for-each-ref",
        "--format=%(refname:short) %(objectname)",
        ref,
    )
    if result.returncode != 0:
        print(
            f"stale-branches: cannot list branches under '{ref}'.",
            file=sys.stderr,
        )
        return None
    tips: dict[str, str] = {}
    for line in result.stdout.splitlines():
        name, _, sha = line.partition(" ")
        if not name or not sha:
            continue
        if name == "HEAD":
            continue
        if strip:
            if not name.startswith(strip):
                continue
            name = name[len(strip):]
        tips[name] = sha
    return tips


def _current_branch() -> str | None:
    """The checked-out branch name, or None on a detached HEAD."""
    result = _git_result("symbolic-ref", "--quiet", "--short", "HEAD")
    return result.stdout.strip() if result.returncode == 0 else None


def _is_merged(sha: str) -> bool:
    """True when `sha` is an ancestor of the protected branch."""
    return _git_result(
        "merge-base", "--is-ancestor", sha, VERSION_BRANCH
    ).returncode == 0


def _delete_local_branch(name: str) -> bool:
    """Delete a verified-merged local branch, reporting a failure."""
    result = _git_result("branch", "-D", name)
    if result.returncode != 0:
        print(
            f"stale-branches: could not delete local '{name}'.",
            file=sys.stderr,
        )
        if result.stderr.strip():
            print(result.stderr.rstrip(), file=sys.stderr)
        return False
    print(f"  deleted local '{name}'")
    return True


def _delete_remote_branch(name: str) -> bool:
    """Delete a verified-merged origin branch, reporting a failure."""
    result = _git_result("push", VERSION_REMOTE, "--delete", name)
    if result.returncode != 0:
        print(
            f"stale-branches: could not delete "
            f"'{VERSION_REMOTE}/{name}'.",
            file=sys.stderr,
        )
        if result.stderr.strip():
            print(result.stderr.rstrip(), file=sys.stderr)
        return False
    print(f"  deleted {VERSION_REMOTE}/{name}")
    return True


def cmd_git_remove_stale_branches() -> int:
    """Delete branches merged into a v0.1 that matches origin/v0.1.

    Fetches and prunes `origin`, then refuses to continue unless local
    `v0.1` and `origin/v0.1` are identical: a stale local branch or a
    remote-only commit would make the merge test describe history nobody
    has. A branch present on both sides with different tips is skipped and
    explained. Everything else is deleted on each side where it exists,
    after a list is shown and a yes/no prompt is answered.
    """
    if not _fetch_origin():
        return 1
    tips = _version_branch_tips()
    if tips is None:
        return 1
    local_tip, remote_tip = tips
    if local_tip != remote_tip:
        print(
            f"stale-branches: local {VERSION_BRANCH} is not up to date with "
            f"{VERSION_REMOTE}/{VERSION_BRANCH}:",
            file=sys.stderr,
        )
        drift = _version_drift(local_tip, remote_tip)
        for line in drift or ["the commits differ"]:
            print(f"  {line}", file=sys.stderr)
        print(
            "Make them identical (fetch, then fast-forward or reset) and "
            "retry; nothing was removed.",
            file=sys.stderr,
        )
        return 1

    local_tips = _branch_tips("refs/heads")
    remote_tips = _branch_tips(
        f"refs/remotes/{VERSION_REMOTE}", f"{VERSION_REMOTE}/"
    )
    if local_tips is None or remote_tips is None:
        return 1

    stale, mismatches = _stale_branches(
        local_tips,
        remote_tips,
        _is_merged,
        protected=(VERSION_BRANCH,),
        current=_current_branch(),
    )
    if mismatches:
        print(
            "stale-branches: skipping branches whose local and origin "
            "tips differ:"
        )
        for line in mismatches:
            print(f"  - {line}")
    if not stale:
        print("stale-branches: nothing to remove.")
        return 0

    print(
        f"stale-branches: these branches are merged into {VERSION_BRANCH}:"
    )
    for branch in stale:
        sides = {
            (True, True): "local + origin",
            (True, False): "local only",
            (False, True): "origin only",
        }[(branch.local, branch.remote)]
        print(f"  - {branch.name} ({sides})")

    if not prompt_yes_no(f"Remove these {len(stale)} branch(es)?"):
        print(
            "stale-branches: aborted; nothing was removed.",
            file=sys.stderr,
        )
        return 1

    local_removed = 0
    remote_removed = 0
    failures = 0
    for branch in stale:
        if branch.local:
            if _delete_local_branch(branch.name):
                local_removed += 1
            else:
                failures += 1
        if branch.remote:
            if _delete_remote_branch(branch.name):
                remote_removed += 1
            else:
                failures += 1
    if failures:
        print(
            f"stale-branches: {failures} deletion(s) failed; "
            "re-run to retry the remaining sides.",
            file=sys.stderr,
        )
        return 1
    print(
        f"stale-branches: removed {local_removed} local and "
        f"{remote_removed} remote branch(es)."
    )
    return 0


class ShipCommit(NamedTuple):
    """One commit on the branch being shipped, from its branch point."""

    sha: str
    subject: str
    body: str


def _is_protected_branch(name: str) -> bool:
    """True when `name` matches the protected version-branch pattern. Pure."""
    return PROTECTED_BRANCH_RE.match(name) is not None


def _ship_branch_slug(subject: str) -> str:
    """A readable branch slug derived from the commit subject. Pure."""
    slug = re.sub(r"[^a-z0-9]+", "-", subject.lower()).strip("-")
    return slug[:48].rstrip("-") or "change"


def _ship_branch_name(subject: str) -> str:
    """The feature branch a protected-branch ship creates. Pure."""
    return f"devpy/{_ship_branch_slug(subject)}"


def _ship_title_error(text: str, label: str = "PR title") -> str | None:
    """Why `text` is not a valid subject or PR title, or None. Pure.

    GitHub appends ` (#N)` to the PR title in the merge subject, so the
    72-column limit includes those five characters in practice; the limit
    here matches the commit subject's.
    """
    if not text.strip():
        return f"{label} is empty"
    if "\n" in text.strip():
        return f"{label} must be one line"
    if len(text) > SHIP_TITLE_COLUMNS:
        return (
            f"{label} is {len(text)} columns (max {SHIP_TITLE_COLUMNS})"
        )
    if text.endswith("."):
        return f"{label} ends with a period"
    return None


def _ship_commit_subject(message: str) -> str:
    """The first line of a commit message, used as its subject. Pure."""
    lines = message.strip().splitlines()
    return lines[0].strip() if lines else ""


def _ship_file_states(
    root: Path = REPO_ROOT,
) -> list[tuple[str, bool]]:
    """The handover files and whether each exists. Pure."""
    return [
        (path.as_posix(), (root / path).is_file())
        for _label, path in SHIP_FILES
    ]


def _parse_commit_records(text: str) -> list[ShipCommit]:
    """Parse `git log` records separated by unit and record markers. Pure.

    `%x1f` separates the fields and `%x1e` the commits, so a body may span
    lines or contain the subject's punctuation without confusing the parser.
    """
    commits: list[ShipCommit] = []
    for raw in text.split("\x1e"):
        raw = raw.strip("\n")
        if not raw:
            continue
        fields = raw.split("\x1f", 2)
        if len(fields) != 3:
            raise ValueError(f"malformed commit record: {raw!r}")
        sha, subject, body = fields
        commits.append(ShipCommit(sha, subject, body.strip("\n")))
    return commits


def _ship_briefing_lines(
    branch: str,
    base: str,
    commits: Iterable[ShipCommit],
    pr: Mapping[str, object] | None,
    files: Iterable[tuple[str, bool]],
) -> list[str]:
    """The compact read-only briefing `git ship --dry-run` prints. Pure."""
    source = (
        "a new devpy/<subject-slug> branch"
        if _is_protected_branch(branch)
        else branch
    )
    lines = [
        f"git ship: {source} -> {VERSION_BRANCH} "
        f"(branch point {base[:12]})"
    ]
    if pr is None:
        lines.append("git ship: no open pull request")
    else:
        state = "draft" if pr.get("isDraft") else "ready"
        lines.append(
            f"git ship: PR #{pr.get('number')} ({state}) {pr.get('url', '')}"
        )
    commit_list = list(commits)
    lines.append(
        f"git ship: {len(commit_list)} commit(s) from the branch point:"
    )
    for commit in commit_list:
        lines.append(f"=== {commit.sha[:12]} {commit.subject}")
        body = commit.body.strip()
        if body:
            lines.extend(body.splitlines())
    states = ", ".join(
        f"{path} ({'found' if exists else 'missing'})"
        for path, exists in files
    )
    lines.append(f"git ship: files: {states}")
    return lines


def _ship_merge_base() -> str | None:
    """The branch point shared with `origin/v0.1`, or None."""
    result = _git_result(
        "merge-base", f"{VERSION_REMOTE}/{VERSION_BRANCH}", "HEAD"
    )
    if result.returncode != 0:
        print(
            "git ship: cannot find the branch point with "
            f"{VERSION_REMOTE}/{VERSION_BRANCH}.",
            file=sys.stderr,
        )
        if result.stderr.strip():
            print(result.stderr.rstrip(), file=sys.stderr)
        return None
    return result.stdout.strip()


def _ship_commits(base: str) -> list[ShipCommit] | None:
    """Every commit from `base` to HEAD, oldest first, or None."""
    result = _git_result(
        "log", "--reverse", "--format=%H%x1f%s%x1f%b%x1e",
        f"{base}..HEAD",
    )
    if result.returncode != 0:
        print("git ship: `git log` failed.", file=sys.stderr)
        if result.stderr.strip():
            print(result.stderr.rstrip(), file=sys.stderr)
        return None
    try:
        return _parse_commit_records(result.stdout)
    except ValueError as error:
        print(f"git ship: {error}", file=sys.stderr)
        return None


def _gh_result(*args: str) -> subprocess.CompletedProcess:
    """Run gh in the repository and capture its output without raising."""
    try:
        return subprocess.run(
            ("gh", *args),
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
    except FileNotFoundError:
        return subprocess.CompletedProcess(
            ("gh", *args), 127, "", "gh is not installed"
        )


def _ship_open_pr(branch: str) -> tuple[bool, dict | None]:
    """The open PR for `branch` against the version branch, if any.

    Returns `(ok, pr)`: `ok` is False on any gh failure so the caller can
    fail closed, while `pr` is None when there is simply no PR.
    """
    command = [
        "pr", "list",
        "--head", branch,
        "--base", VERSION_BRANCH,
        "--state", "open",
        "--limit", "10",
        "--json", "number,title,isDraft,url",
    ]
    result = _gh_result(*command)
    if result.returncode != 0:
        print("git ship: `gh pr list` failed.", file=sys.stderr)
        if result.stderr.strip():
            print(result.stderr.rstrip(), file=sys.stderr)
        return False, None
    try:
        data = json.loads(result.stdout or "[]")
    except json.JSONDecodeError as error:
        print(
            f"git ship: invalid JSON from gh: {error}", file=sys.stderr
        )
        return False, None
    if not isinstance(data, list):
        print("git ship: expected a JSON array from gh.", file=sys.stderr)
        return False, None
    if len(data) > 1:
        print(
            "git ship: more than one open pull request targets "
            f"{VERSION_BRANCH} for {branch}.",
            file=sys.stderr,
        )
        return False, None
    for item in data:
        if not isinstance(item, dict) or "number" not in item:
            print(
                f"git ship: unexpected pull request from gh: {item!r}",
                file=sys.stderr,
            )
            return False, None
    return True, data[0] if data else None


def _host_github_token() -> str | None:
    """The host's GitHub token, from the environment or `gh auth token`."""
    for name in ("GH_TOKEN", "GITHUB_TOKEN"):
        value = os.environ.get(name)
        if value and value.strip():
            return value.strip()
    try:
        result = subprocess.run(
            ("gh", "auth", "token"),
            capture_output=True,
            text=True,
            check=False,
        )
    except FileNotFoundError:
        print(
            "git ship: `gh` is not installed on the host, and neither "
            "GH_TOKEN nor GITHUB_TOKEN is set.",
            file=sys.stderr,
        )
        return None
    if result.returncode != 0 or not result.stdout.strip():
        print(
            "git ship: could not read the GitHub token from `gh auth "
            "token`; authenticate gh on the host or set GH_TOKEN.",
            file=sys.stderr,
        )
        if result.stderr.strip():
            print(result.stderr.rstrip(), file=sys.stderr)
        return None
    return result.stdout.strip()


def _read_ship_file(
    path: Path, label: str, root: Path = REPO_ROOT
) -> str | None:
    """Read one handover file, explaining a missing or unreadable one."""
    try:
        return (root / path).read_text(encoding="utf-8")
    except FileNotFoundError:
        print(
            f"git ship: missing {path.as_posix()} ({label}).",
            file=sys.stderr,
        )
    except OSError as error:
        print(
            f"git ship: cannot read {path.as_posix()}: {error}",
            file=sys.stderr,
        )
    return None


def _ship_texts(
    root: Path = REPO_ROOT,
) -> tuple[str, str, str] | None:
    """The validated commit message, PR title, and PR body, or None.

    All three are checked before anything is staged, so a malformed title
    cannot leave a commit behind that still needs a pull request.
    """
    commit = _read_ship_file(SHIP_COMMIT_FILE, "commit message", root)
    title = _read_ship_file(SHIP_PR_TITLE_FILE, "PR title", root)
    body = _read_ship_file(SHIP_PR_BODY_FILE, "PR body", root)
    if commit is None or title is None or body is None:
        return None
    error = _ship_title_error(
        _ship_commit_subject(commit), "commit subject"
    )
    if error is not None:
        print(f"git ship: {error}.", file=sys.stderr)
        return None
    title = title.strip()
    error = _ship_title_error(title)
    if error is not None:
        print(f"git ship: {error}.", file=sys.stderr)
        return None
    return commit, title, body


def _ship_fetch_base() -> bool:
    """Refresh `origin/v0.1`, so the branch point and PR base are current."""
    result = _git_result("fetch", VERSION_REMOTE, VERSION_BRANCH)
    if result.returncode == 0:
        return True
    print(
        f"git ship: `git fetch {VERSION_REMOTE} {VERSION_BRANCH}` failed.",
        file=sys.stderr,
    )
    if result.stderr.strip():
        print(result.stderr.rstrip(), file=sys.stderr)
    return False


def _ship_work_branch(subject: str) -> str | None:
    """The branch to commit on, creating the devpy branch when protected."""
    branch = _current_branch()
    if branch is None:
        print(
            "git ship: HEAD is detached; checkout a branch.",
            file=sys.stderr,
        )
        return None
    if not _is_protected_branch(branch):
        return branch
    name = _ship_branch_name(subject)
    result = _git_result("switch", "-c", name)
    if result.returncode != 0:
        print(
            f"git ship: could not create branch '{name}'.",
            file=sys.stderr,
        )
        if result.stderr.strip():
            print(result.stderr.rstrip(), file=sys.stderr)
        return None
    return name


def _ship_stage() -> bool:
    """Stage every change, including untracked files."""
    result = _git_result("add", "-A")
    if result.returncode == 0:
        return True
    print("git ship: `git add -A` failed.", file=sys.stderr)
    if result.stderr.strip():
        print(result.stderr.rstrip(), file=sys.stderr)
    return False


def _ship_commit_if_needed() -> tuple[bool, bool]:
    """Commit the index when it has changes. `(ok, committed)`."""
    result = _git_result("diff", "--cached", "--quiet")
    if result.returncode == 0:
        return True, False
    if result.returncode != 1:
        print(
            "git ship: `git diff --cached --quiet` failed.",
            file=sys.stderr,
        )
        if result.stderr.strip():
            print(result.stderr.rstrip(), file=sys.stderr)
        return False, False
    result = _git_result("commit", "-F", SHIP_COMMIT_FILE.as_posix())
    if result.returncode != 0:
        print("git ship: `git commit` failed.", file=sys.stderr)
        material = result.stderr.strip() or result.stdout.strip()
        if material:
            print(material, file=sys.stderr)
        return False, False
    return True, True


def _ship_push(branch: str) -> bool:
    """Push the branch and set its upstream."""
    result = _git_result("push", "-u", VERSION_REMOTE, branch)
    if result.returncode == 0:
        return True
    print(
        f"git ship: `git push -u {VERSION_REMOTE} {branch}` failed.",
        file=sys.stderr,
    )
    material = result.stderr.strip() or result.stdout.strip()
    if material:
        print(material, file=sys.stderr)
    return False


def _ship_head_sha() -> str:
    """The current commit's short SHA, or `?` when it cannot be read."""
    result = _git_result("rev-parse", "--short", "HEAD")
    return result.stdout.strip() if result.returncode == 0 else "?"


def _ship_merge_settings() -> bool:
    """Ensure the merge commit takes the PR title and description.

    A wrong setting silently drops the description from the merge commit,
    so read it and repair it before opening the pull request.
    """
    result = _gh_result("api", "repos/{owner}/{repo}")
    if result.returncode != 0:
        print(
            "git ship: could not read the GitHub merge settings.",
            file=sys.stderr,
        )
        if result.stderr.strip():
            print(result.stderr.rstrip(), file=sys.stderr)
        return False
    try:
        settings = json.loads(result.stdout)
    except json.JSONDecodeError as error:
        print(
            f"git ship: invalid JSON for the merge settings: {error}",
            file=sys.stderr,
        )
        return False
    if not isinstance(settings, dict):
        print("git ship: unexpected merge settings from gh.", file=sys.stderr)
        return False
    if (
        settings.get("merge_commit_title") == "PR_TITLE"
        and settings.get("merge_commit_message") == "PR_BODY"
    ):
        return True
    patch = _gh_result(
        "api", "-X", "PATCH", "repos/{owner}/{repo}",
        "-f", "merge_commit_title=PR_TITLE",
        "-f", "merge_commit_message=PR_BODY",
    )
    if patch.returncode == 0:
        return True
    print(
        "git ship: could not repair the GitHub merge settings.",
        file=sys.stderr,
    )
    if patch.stderr.strip():
        print(patch.stderr.rstrip(), file=sys.stderr)
    return False


def _pr_number_from_url(url: str) -> int | None:
    """The pull request number at the end of a GitHub PR URL. Pure."""
    match = re.search(r"/pull/([0-9]+)/?$", url.strip())
    return int(match.group(1)) if match is not None else None


def _ship_body_with_link(body: str, url: str) -> str:
    """The PR body with its `pull_request:` trailer pointing at `url`.

    An existing trailer is replaced, because a repeated run may be editing
    a different pull request than the one the file was first written for.
    """
    trailer = f"pull_request: {url}"
    lines = body.rstrip().splitlines()
    for index, line in enumerate(lines):
        if re.match(r"^pull_request:\s*\S+", line):
            lines[index] = trailer
            return "\n".join(lines) + "\n"
    stripped = body.rstrip()
    if not stripped:
        return trailer + "\n"
    return f"{stripped}\n\n{trailer}\n"


def _ship_write_body(root: Path, body: str) -> bool:
    """Write the final body to the handover file `gh --body-file` reads."""
    try:
        (root / SHIP_PR_BODY_FILE).write_text(body, encoding="utf-8")
    except OSError as error:
        print(
            f"git ship: cannot write {SHIP_PR_BODY_FILE.as_posix()}: {error}",
            file=sys.stderr,
        )
        return False
    return True


def _ship_pr_create(
    branch: str, title: str, body_file: Path
) -> tuple[bool, str | None]:
    """Open a draft PR and return its URL."""
    result = _gh_result(
        "pr", "create",
        "--draft",
        "--base", VERSION_BRANCH,
        "--head", branch,
        "--title", title,
        "--body-file", body_file.as_posix(),
    )
    if result.returncode != 0:
        print("git ship: `gh pr create` failed.", file=sys.stderr)
        material = result.stderr.strip() or result.stdout.strip()
        if material:
            print(material, file=sys.stderr)
        return False, None
    lines = [line for line in result.stdout.splitlines() if line.strip()]
    if not lines or not lines[-1].startswith("https://"):
        print(
            "git ship: `gh pr create` did not print a pull request URL.",
            file=sys.stderr,
        )
        return False, None
    return True, lines[-1].strip()


def _ship_pr_edit(
    number: int, title: str, body_file: Path
) -> bool:
    """Replace the pull request's title and body."""
    result = _gh_result(
        "pr", "edit", str(number),
        "--title", title,
        "--body-file", body_file.as_posix(),
    )
    if result.returncode == 0:
        return True
    print(
        f"git ship: `gh pr edit {number}` failed.",
        file=sys.stderr,
    )
    material = result.stderr.strip() or result.stdout.strip()
    if material:
        print(material, file=sys.stderr)
    return False


def _ship_pr_ready(number: int) -> bool:
    """Mark the pull request ready for review."""
    result = _gh_result("pr", "ready", str(number))
    if result.returncode == 0:
        return True
    print(
        f"git ship: `gh pr ready {number}` failed.",
        file=sys.stderr,
    )
    material = result.stderr.strip() or result.stdout.strip()
    if material:
        print(material, file=sys.stderr)
    return False


def _ship_publish_pr(
    branch: str,
    title: str,
    body: str,
    root: Path = REPO_ROOT,
) -> tuple[bool, int | None]:
    """Create or update the PR, add the link, and make it ready."""
    ok, pr = _ship_open_pr(branch)
    if not ok:
        return False, None
    created = pr is None
    if created:
        ok, url = _ship_pr_create(
            branch, title, SHIP_PR_BODY_FILE
        )
        if not ok or url is None:
            return False, None
        number = _pr_number_from_url(url)
        if number is None:
            print(
                f"git ship: cannot read a PR number from '{url}'.",
                file=sys.stderr,
            )
            return False, None
    else:
        number = pr.get("number")
        url = str(pr.get("url") or "")
        if not isinstance(number, int) or not url:
            print(
                "git ship: unexpected pull request from gh.",
                file=sys.stderr,
            )
            return False, None
    if not _ship_write_body(root, _ship_body_with_link(body, url)):
        return False, None
    if not _ship_pr_edit(number, title, SHIP_PR_BODY_FILE):
        return False, None
    draft = created or bool(pr and pr.get("isDraft"))
    if draft and not _ship_pr_ready(number):
        return False, None
    return True, number


def _ship_remove_files(root: Path = REPO_ROOT) -> None:
    """Remove the handover files after a completely successful run."""
    for _label, path in SHIP_FILES:
        try:
            (root / path).unlink()
        except FileNotFoundError:
            continue
        except OSError as error:
            print(
                f"git ship: cannot remove {path.as_posix()}: {error}",
                file=sys.stderr,
            )


class ShipPush(NamedTuple):
    """What the commit-and-push half hands to the pull request half."""

    branch: str
    sha: str
    title: str
    body: str


def _ship_commit_and_push() -> ShipPush | None:
    """Commit the handover message, then push the branch."""
    texts = _ship_texts()
    if texts is None:
        return None
    commit_message, title, body = texts
    subject = _ship_commit_subject(commit_message)
    if not _ship_fetch_base():
        return None
    branch = _ship_work_branch(subject)
    if branch is None:
        return None
    if not _ship_stage():
        return None
    ok, _committed = _ship_commit_if_needed()
    if not ok:
        return None
    if not _ship_push(branch):
        return None
    return ShipPush(branch, _ship_head_sha(), title, body)


def _ship_real() -> int:
    """Commit, push, and leave the pull request ready for review."""
    pushed = _ship_commit_and_push()
    if pushed is None:
        return 1
    if not _ship_merge_settings():
        return 1
    ok, number = _ship_publish_pr(
        pushed.branch, pushed.title, pushed.body
    )
    if not ok or number is None:
        return 1
    _ship_remove_files()
    print(
        f"git ship: ok ({pushed.branch} -> {VERSION_BRANCH}, "
        f"PR #{number} ready, {pushed.sha})"
    )
    return 0


def _ship(dry_run: bool) -> int:
    """Run the in-container half of `git ship`."""
    if not dry_run:
        return _ship_real()
    branch = _current_branch()
    if branch is None:
        print(
            "git ship: HEAD is detached; checkout a branch.",
            file=sys.stderr,
        )
        return 1
    base = _ship_merge_base()
    if base is None:
        return 1
    commits = _ship_commits(base)
    if commits is None:
        return 1
    ok, pr = _ship_open_pr(branch)
    if not ok:
        return 1
    print("\n".join(_ship_briefing_lines(
        branch, base, commits, pr, _ship_file_states()
    )))
    return 0


def cmd_git_ship(dry_run: bool = False) -> int:
    """Commit, push, and leave a pull request ready for review.

    Reads the text from .git/commit_msg.txt, .git/pr_title.txt, and
    .git/pr_body.md. With --dry-run it only reports the branch point,
    existing pull request, commits, and which handover files exist.
    """
    if not is_in_container():
        token = _host_github_token()
        if token is None:
            return 1
        os.environ["GH_TOKEN"] = token
        trailing = ["git", "ship"]
        if dry_run:
            trailing.append("--dry-run")
        change_to_container(trailing)
    return _ship(dry_run)


def ci_irrelevant_only(
    changed: Iterable[str],
    prefixes: tuple[str, ...] = CI_IGNORED_PREFIXES,
    suffixes: tuple[str, ...] = CI_IGNORED_SUFFIXES,
) -> bool:
    """True when no changed path can affect the build, tests, or checks.

    Markdown and IDE configuration are never read by CI. An empty list is not
    such a change: with no diff there is nothing to justify skipping, so the
    caller runs every check. Pure, so the rule is unit-testable.
    """
    paths = list(changed)
    if not paths:
        return False
    return all(
        path.lower().endswith(suffixes) or path.startswith(prefixes)
        for path in paths
    )


def _commit_exists(sha: str, root: Path = REPO_ROOT) -> bool:
    """True when `sha` names a commit the repository can resolve."""
    return subprocess.run(
        ("git", "cat-file", "-e", f"{sha}^{{commit}}"),
        cwd=root,
        capture_output=True,
        text=True,
    ).returncode == 0


def _changed_files(
    base: str, head: str, root: Path = REPO_ROOT
) -> list[str] | None:
    """Paths changed between two commits, or None when it cannot be told.

    None means "run every CI check": a zero or unknown base (new branch,
    force-push) must not count as a reason to skip. An empty diff returns an
    empty list, which `ci_irrelevant_only` also rejects.
    """
    if not base or not set(base) - {"0"}:
        return None
    if not _commit_exists(base, root):
        return None
    result = subprocess.run(
        ("git", "diff", "--name-only", base, head),
        cwd=root,
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        return None
    return result.stdout.splitlines()


def _missing_submodules(markers: dict[str, str] = SUBMODULE_MARKERS,
                        root: Path = REPO_ROOT) -> list[str]:
    """Submodule paths that are not checked out yet. Pure (testable).

    A gitlink is recorded in the index whether or not the working tree actually
    has the sources, so presence is decided by the per-submodule marker file
    (e.g. `include/boost/sml.hpp`), which only exists once it is fetched.
    """
    return [
        path
        for path, marker in markers.items()
        if not (root / marker).is_file()
    ]


def _submodule_update_command(paths: list[str]) -> list[str]:
    """The `git submodule update` argv that fetches `paths`. Pure (testable).

    `--init` registers the submodule in `.git/config` and `--recursive` covers
    any nested submodules (boost-ext/sml has none today, but the flag keeps a
    future one from silently staying empty). Only the named paths are touched,
    so an unrelated submodule is left exactly as the caller left it.
    """
    return [
        "git", "submodule", "update", "--init", "--recursive", "--", *paths
    ]


def _ensure_submodules() -> int:
    """Check the vendored submodules out if they are missing. No container hop.

    Called at the start of `build`, `test`, and `clang-tidy`, so a bare clone
    builds without a manual `git submodule update`. When every marker is
    present this does nothing (the common case), so it costs one `stat` per
    submodule on every build.
    """
    missing = _missing_submodules()
    if not missing:
        return 0
    if not _quiet():
        print(
            f"Fetching {len(missing)} missing git submodule(s): "
            f"{' '.join(missing)}"
        )
    return run_task(
        _submodule_update_command(missing),
        "submodules",
        _filter_all,
    )


def cmd_submodules() -> int:
    """Fetch (check out) the vendored git submodules, e.g. boost-ext/sml.

    Idempotent: submodules already checked out at the pinned commit are left
    alone. Run it once after a fresh clone, or whenever `.gitmodules` changes
    — `build`, `test`, and `clang-tidy` also call it automatically, and CI
    runs it as its own step so a fetch failure is reported on its own.
    """
    change_to_container()
    missing = _missing_submodules()
    if not missing:
        print("Submodules: already checked out")
        return 0
    return run(_submodule_update_command(missing))


def _clean_scopes(arguments: list[str]) -> list[Path] | None:
    """The paths a clean command operates on, repo root by default.

    Each argument is a directory, file, or glob inside the repository. Named
    scopes are processed in platform-layer order. With no arguments the whole
    repository is cleaned (`/project` in the container).
    """
    if arguments:
        scopes = _expand_path_scopes(arguments)
        return None if scopes is None else _ordered_by_layer(scopes)
    return [REPO_ROOT]


# Ignored CLion-generated files that `clean` must preserve. The compilation
# database is expensive to regenerate. The generated `.idea` files (profiles,
# run configurations, and module) are excluded too: they are cheap to recreate
# with `clion-run-configs`, but removing them under a running IDE is not.
CLEAN_EXCLUDES = (
    ".clion/compile_commands.json",
    ".idea/cmake.xml",
    ".idea/runConfigurations/",
    ".idea/esp32_sensors.iml",
)


def cmd_clean(arguments: list[str]) -> int:
    """Remove ignored build products (git clean -fdX) in the selected paths.

    Removes files and directories ignored by git, such as idf.py build output,
    without touching tracked files or untracked source files. CLion's compile
    database and the generated `.idea` files (profiles, run configurations,
    and module) are preserved. With no arguments the
    search starts at the repository root; otherwise each argument is a
    directory or file inside the repository.
    """
    scopes = _clean_scopes(arguments)
    if scopes is None:
        return 1
    change_to_container(_project_container_arguments("clean", scopes))
    paths = [_repo_relative(scope) for scope in scopes]
    excludes = [arg for pattern in CLEAN_EXCLUDES for arg in ("-e", pattern)]
    return run(["git", "clean", "-fdX", *excludes, "--", *paths])


def cmd_pull() -> int:
    """Pull the pinned prebuilt dev image from the registry."""
    if is_in_container():
        print("Image cannot be pulled while in container", file=sys.stderr)
        return 1
    return run(["docker", "pull", DEV_IMAGE])


def _image_command() -> list[str]:
    """`docker build` argv for the dev image. Pure, so it is unit-testable.

    The context is `docker/`, not the repo root: that is where the Dockerfile
    and docker-compose.yml live, and it is what compose's `build.context: .`
    resolves to. Using the repo root as the context would find no Dockerfile.
    """
    return ["docker", "build", "-t", LOCAL_IMAGE, "-f", DOCKERFILE,
            DOCKER_DIR]


def cmd_image() -> int:
    """Build the dev image locally from the Dockerfile. Not needed normally."""
    if is_in_container():
        print("Image cannot be built while in container", file=sys.stderr)
        return 1
    return run(_image_command())


def cmd_up() -> int:
    """Start the long-running dev container in the background.

    Runs `docker compose up -d` for the `dev` service, the same container
    `ssh` connects to and CLion's Dev Container uses. Host-only: compose is
    not available inside the container.
    """
    if is_in_container():
        print("up: run this on the host; inside use `shell`.", file=sys.stderr)
        return 1
    _ensure_vscode_server_host_dir()
    return run(_compose_command("up", "-d", DEV_SSH_SERVICE))


def cmd_down() -> int:
    """Stop and remove the long-running dev container.

    Runs `docker compose down --remove-orphans` with the repository's compose
    file, so a later `up` starts from a clean container and a fresh Toolbox
    log. Host-only, like `up`.
    """
    if is_in_container():
        print("down: run this on the host; inside use `shell`.",
              file=sys.stderr)
        return 1
    return run(_compose_command("down", "--remove-orphans"))


def _idf(
    directory: str, build_dir: str, *args: str, port: str | None = None
) -> list[str]:
    """`idf.py` argv for a project directory relative to the repo root. Pure.

    The build directory lives inside the project directory. `port`, when set,
    is the serial device `idf.py -p` must use: with both USB ports plugged in,
    autodetection can pick the USB-JTAG port and fail to flash.
    """
    port_args = ("-p", port) if port else ()
    return ["idf.py", *port_args, "-C", directory,
            "-B", f"{directory}/{build_dir}", *args]


def _configured_port(
    env: Mapping[str, str] | None = None
) -> str | None:
    """`ESP32_PORT` as `idf.py -p` expects it, or None. Pure (testable)."""
    values = os.environ if env is None else env
    value = values.get("ESP32_PORT", "").strip()
    return value or None


def _path_pattern(
    argument: str, root: Path = REPO_ROOT, cwd: Path | None = None
) -> Path:
    """`argument` as a path under `root`, without requiring it to exist.

    `/project/...` is the name the container gives the repository, so it maps
    onto `root` on either side of the container hop. A relative argument is
    resolved against the caller's working directory. Pure.
    """
    path = Path(argument)
    if path.is_absolute():
        try:
            return root / path.relative_to(CONTAINER_PROJECT_ROOT)
        except ValueError:
            return path
    return (cwd or Path.cwd()) / path


def _layer_order(path: Path | str, root: Path = REPO_ROOT) -> tuple[int, int]:
    """The platform-layer order key for `path`; lower means lower layer.

    Repo-relative paths and `/project/...` container paths are both accepted.
    The longest matching prefix wins, so `components/hal/hal_stub` is ordered
    before the other HAL components even though both sit under
    `components/hal`. A path with no entry in `LAYER_ORDER` is unlayered and
    sorts before the stack.
    """
    candidate = _path_pattern(str(path), root=root, cwd=root)
    relative = _repo_relative(candidate, root)
    best_length = -1
    order = UNLAYERED_ORDER
    for prefix, prefix_order in LAYER_ORDER:
        if relative == prefix or relative.startswith(f"{prefix}/"):
            if len(prefix) > best_length:
                best_length = len(prefix)
                order = prefix_order
    return order


def _identity_path(path: Path | str) -> Path | str:
    """`path` itself; the default extractor for `_ordered_by_layer`."""
    return path


def _ordered_by_layer(
    items: Iterable[_T],
    root: Path = REPO_ROOT,
    path_of: Callable[[_T], Path | str] = _identity_path,
) -> list[_T]:
    """`items` in platform-layer order, stable within one layer.

    Callers feed this the paths or projects a command has already selected; it
    never changes which items are selected, only the order they are processed.
    """
    return sorted(
        items,
        key=lambda item: _layer_order(path_of(item), root),
    )


def _resolve_path(
    argument: str, root: Path = REPO_ROOT, cwd: Path | None = None
) -> Path | None:
    """Resolve one path argument, or None when it is outside `root`. Pure.

    Existence is checked by the caller: directories, files, and glob matches
    all use this mapping before their own validation.
    """
    path = _path_pattern(argument, root=root, cwd=cwd).resolve()
    if path == root or root in path.parents:
        return path
    return None


def _resolve_directory(
    argument: str, root: Path = REPO_ROOT, cwd: Path | None = None
) -> Path | None:
    """Resolve one `build`/`test` argument to a directory.

    Returns None for anything that is not a directory inside the repository.
    Pure apart from `stat()`.
    """
    path = _resolve_path(argument, root=root, cwd=cwd)
    return path if path is not None and path.is_dir() else None


def _expand_path_scopes(
    arguments: list[str], root: Path = REPO_ROOT, cwd: Path | None = None
) -> list[Path] | None:
    """Expand `clang-tidy`/`format` arguments into repository paths. Pure.

    Each argument may name a directory or a file, or be a glob matching
    either. The shell normally expands a glob, but a quoted one (e.g.
    `'*/nvs.*'`) is expanded here so both spellings behave the same. Paths
    are de-duplicated in argument order; an argument that matches nothing, or
    anything outside the repository, is reported and rejected. Nearly pure
    (globbing and `stat`, no subprocesses).
    """
    scopes: list[Path] = []
    for argument in arguments:
        pattern = _path_pattern(argument, root=root, cwd=cwd)
        if any(magic in argument for magic in GLOB_MAGIC):
            candidates = sorted(
                Path(match).resolve()
                for match in glob.glob(str(pattern), recursive=True)
            )
            if not candidates:
                print(
                    f"'{argument}' matches no files or directories inside "
                    f"the repository '{root}'.",
                    file=sys.stderr,
                )
                return None
        else:
            candidates = [pattern.resolve()]

        for path in candidates:
            if path != root and root not in path.parents:
                print(
                    f"'{argument}' is outside the repository '{root}' "
                    "(paths outside it are rejected).",
                    file=sys.stderr,
                )
                return None
            if not path.is_dir() and not path.is_file():
                print(
                    f"'{argument}' does not exist inside the repository "
                    f"'{root}'.",
                    file=sys.stderr,
                )
                return None
            if path not in scopes:
                scopes.append(path)
    return scopes


def _parse_path_scopes(
    arguments: list[str],
    extensions: tuple[str, ...] = EXTENSIONS,
    root: Path = REPO_ROOT,
    cwd: Path | None = None,
) -> list[Path] | None:
    """The directories and source files named by `clang-tidy`/`format`.

    Directory arguments keep their existing meaning: everything under them.
    A file must have one of `extensions`, so a typo such as `nvs.md` fails
    loudly instead of silently doing nothing. A scope inside a vendored tree
    is rejected; glob matches inside one, and glob matches that are not
    sources, are ignored instead.
    """
    scopes: list[Path] = []
    for argument in arguments:
        from_glob = any(magic in argument for magic in GLOB_MAGIC)
        paths = _expand_path_scopes([argument], root=root, cwd=cwd)
        if paths is None:
            return None

        for path in paths:
            relative = _repo_relative(path, root)
            if _is_vendored_path(relative):
                if from_glob:
                    continue
                print(
                    f"'{relative}' is vendored and cannot be checked; "
                    "vendored sources are never changed.",
                    file=sys.stderr,
                )
                return None
            if path.is_file() and path.suffix not in extensions:
                if from_glob:
                    continue
                print(
                    f"'{relative}' is not a source file "
                    f"({', '.join(extensions)}).",
                    file=sys.stderr,
                )
                return None
            if path not in scopes:
                scopes.append(path)
    return scopes


def _start_directory(
    root: Path = REPO_ROOT, cwd: Path | None = None
) -> Path | None:
    """The directory `build`/`test` start from when given none. Pure.

    The caller's current directory, so `cd components/utility && dev.py
    test-linux` tests that subtree. None means the caller is outside the
    repository, which the commands reject rather than silently operating on
    a tree the caller did not name.
    """
    current = (cwd or Path.cwd()).resolve()
    if current == root or root in current.parents:
        return current
    return None


def _start_directories(
    arguments: list[str], root: Path = REPO_ROOT
) -> list[Path] | None:
    """The directories a command operates on, defaulting to the cwd.

    Returns None after printing when an argument is not a directory inside
    the repository, or when the caller's directory is outside it.
    """
    directories = _parse_directories(arguments, root=root)
    if directories is None:
        return None
    if directories:
        return directories
    start = _start_directory(root=root)
    if start is None:
        print(
            f"The current directory '{Path.cwd().resolve()}' is outside the "
            f"repository '{root}'; run from inside it or name a directory "
            f"under it.",
            file=sys.stderr,
        )
        return None
    return [start]


def _parse_directories(
    arguments: list[str], root: Path = REPO_ROOT, cwd: Path | None = None
) -> list[Path] | None:
    """Resolve `build`/`test` arguments to repository directories.

    No arguments means an empty list; `build` and `test` then use
    `_start_directory`. A path that is not a directory inside the repository
    prints an error and returns None so the caller can exit non-zero. Named
    directories are returned in platform-layer order, lowest first.
    """
    if not arguments:
        return []
    directories: list[Path] = []
    for argument in arguments:
        directory = _resolve_directory(argument, root=root, cwd=cwd)
        if directory is None:
            print(
                f"'{argument}' is not a directory inside the repository "
                f"'{root}' (directories outside it are rejected).",
                file=sys.stderr,
            )
            return None
        directories.append(directory)
    return _ordered_by_layer(directories, root=root)


def _carrying_directory(
    directory: Path,
    projects_at: Callable[[Path, Path], list[Project]],
    description: str,
    root: Path = REPO_ROOT,
) -> Path | None:
    """The nearest directory at or above `directory` the command can run in.

    A directory that has no `description` cannot run the command, so it is
    reported and its parent is tried instead; the climb repeats until a
    directory yields a project, and stops at the repository root. The root
    always has one of every project kind, so an empty root means the command
    would have nothing to do anywhere -- a bug in this script rather than a
    caller error. Pure apart from the report (testable).
    """
    root = root.resolve()
    current = directory.resolve()
    while True:
        if projects_at(current, root):
            return current
        if current == root:
            print(
                f"The repository root '{_repo_relative(root, root)}' has no "
                f"{description}; that is a bug in dev.py.",
                file=sys.stderr,
            )
            return None
        parent = current.parent
        print(
            f"No {description} in '{_repo_relative(current, root)}'; "
            f"using its parent '{_repo_relative(parent, root)}'.",
            file=sys.stderr,
        )
        current = parent


def _escalated_directories(
    directories: list[Path],
    projects_at: Callable[[Path, Path], list[Project]],
    description: str,
    root: Path = REPO_ROOT,
) -> list[Path] | None:
    """`directories`, each replaced by the closest ancestor it can run in.

    `projects_at(directory, root)` is the command's own selection: a
    non-empty result means the directory can run it. Each rejected directory
    has already been reported by `_carrying_directory`, and its parent is
    selected instead (see that helper for the climb). The result is
    de-duplicated so two arguments that climb to the same directory do not
    run the command there twice. None means the root could not run it, which
    `_carrying_directory` has reported as a bug. Pure apart from the reports
    (testable).
    """
    escalated: list[Path] = []
    for directory in directories:
        chosen = _carrying_directory(directory, projects_at, description, root)
        if chosen is None:
            return None
        if chosen not in escalated:
            escalated.append(chosen)
    return escalated


def _escalated_scopes(
    scopes: list[Path],
    projects_at: Callable[[Path, Path], list[Project]],
    description: str,
    root: Path = REPO_ROOT,
) -> list[Path] | None:
    """Like `_escalated_directories`, but leaves named files alone.

    A directory that cannot run the command climbs to a parent that can; an
    explicit file already names exactly what the command operates on, so it
    is never replaced by its parent. The result is de-duplicated, so naming
    both a directory and a file below it does not run twice.
    """
    escalated: list[Path] = []
    for scope in scopes:
        if scope.is_file():
            if scope not in escalated:
                escalated.append(scope)
            continue
        chosen = _carrying_directory(scope, projects_at, description, root)
        if chosen is None:
            return None
        if chosen not in escalated:
            escalated.append(chosen)
    return escalated


_ANALYZER_FLAG = "--analyzer"
ANALYZER_SCRIPT = "scripts/gcc_analyzer.py"
_TRUE_VALUES = frozenset({"1", "true", "yes", "on"})
_FALSE_VALUES = frozenset({"0", "false", "no", "off"})


def _bool_value(text: str) -> bool:
    """Parse the boolean value accepted by `--analyzer=`."""
    lowered = text.lower()
    if lowered in _TRUE_VALUES:
        return True
    if lowered in _FALSE_VALUES:
        return False
    raise argparse.ArgumentTypeError(
        f"expected a boolean (true/false), got {text!r}"
    )


def _normalize_analyzer_argv(argv: list[str]) -> list[str]:
    """Turn a bare `--analyzer` into `--analyzer=true`.

    The value must be attached with `=`, so a bare `--analyzer` cannot consume
    the next token (a directory) as its value. Pure (testable).
    """
    return [
        f"{_ANALYZER_FLAG}=true" if token == _ANALYZER_FLAG else token
        for token in argv
    ]


def _analyzer_define(analyzer: bool) -> str:
    """The CMake cache value that turns the GCC analyzer on or off.

    Always passed explicitly (ON *and* OFF) so switching `--analyzer=false`
    cannot leave a previous ON in a subproject's cache.
    """
    return f"-DTHERMO_GCC_ANALYZER={'ON' if analyzer else 'OFF'}"


def _analyzer_build_dir(target: str) -> str:
    """The build directory `build --analyzer` owns for `target`. Pure.

    Separate from the normal tree so the analyzer's configure cannot leak into
    a later build, and vice versa.
    """
    if target == "linux":
        return TEST_ANALYZER_BUILD_DIR
    return FW_ANALYZER_BUILD_DIR


def _analyzer_command(build_dir: Path) -> list[str]:
    """The driver argv that analyzes one configured build tree. Pure."""
    return [sys.executable, str(REPO_ROOT / ANALYZER_SCRIPT), str(build_dir)]


def _current_idf_version() -> str | None:
    """The container's ESP-IDF identifier, or None when it is unavailable."""
    idf_path = os.environ.get("IDF_PATH")
    if not idf_path:
        return None
    try:
        result = subprocess.run(
            ("git", "-C", idf_path, "describe", "--tags", "--always"),
            capture_output=True,
            text=True,
            check=False,
        )
    except OSError:
        return None
    version = result.stdout.strip()
    return version if result.returncode == 0 and version else None


def _recorded_idf_version(root: Path = REPO_ROOT) -> str | None:
    """The ESP-IDF build the stability suite last passed under."""
    path = root / ESP_IDF_STABILITY_DIR / ESP_IDF_STABILITY_VERSION_FILE
    try:
        version = path.read_text(encoding="utf-8").strip()
    except OSError:
        return None
    return version or None


def _stability_is_due(current: str | None, recorded: str | None) -> bool:
    """Whether the stability suite must be built and run. Pure (testable).

    The suite pins `esp_private` ESP-IDF behaviour, so it only needs to run
    again when the container's ESP-IDF build differs from the one it last
    passed under. An unreadable current version or a missing record counts
    as a change: silently skipping the tripwire is the worse failure.
    """
    return current is None or recorded is None or current != recorded


def _selects_stability(
    directories: list[Path], root: Path = REPO_ROOT
) -> bool:
    """Whether the caller named the stability suite's own directory. Pure."""
    suite = (root / ESP_IDF_STABILITY_DIR).resolve()
    return any(directory.resolve() == suite for directory in directories)


def _stability_suite_enabled(
    directories: list[Path], root: Path = REPO_ROOT
) -> bool:
    """Whether this selection should build and run the stability suite."""
    if _selects_stability(directories, root):
        return True
    return _stability_is_due(
        _current_idf_version(), _recorded_idf_version(root)
    )


def _active_subprojects(root: Path = REPO_ROOT) -> tuple[str, ...]:
    """`ROOT_SUBPROJECTS` without the stability suite on a known version."""
    if _stability_is_due(
        _current_idf_version(), _recorded_idf_version(root)
    ):
        return ROOT_SUBPROJECTS
    return tuple(
        name
        for name in ROOT_SUBPROJECTS
        if name != ESP_IDF_STABILITY_SUBPROJECT
    )


def _root_build_commands(
    subprojects: tuple[str, ...] = ROOT_SUBPROJECTS,
) -> list[list[str]]:
    """Configure and build the root aggregator project. Pure (testable).

    The root project is plain CMake (not ESP-IDF). `SUBPROJECTS` is passed
    explicitly on every configure: its cached value can name subprojects that
    have since been removed, which the root CMakeLists rejects. Keeping the
    list here also makes the generated root build independent of an older
    cache. `THERMO_GCC_ANALYZER` is always passed as OFF: `build --analyzer`
    is a static check driven by `gcc_analyzer.py`, not a build. Returns the
    configure command followed by the build command.
    """
    return [
        [
            "cmake",
            "-S", ".",
            "-B", ROOT_BUILD_DIR,
            f"-DSUBPROJECTS={';'.join(subprojects)}",
            _analyzer_define(False),
        ],
        ["cmake", "--build", ROOT_BUILD_DIR],
    ]


def _build_all() -> int:
    """Build every subproject through the root aggregator. No container hop."""
    subprojects = _active_subprojects()
    started = time.monotonic()
    for index, cmd in enumerate(_root_build_commands(subprojects)):
        label = "build configure" if index == 0 else "build"
        rc = run_task(cmd, label)
        if rc != 0:
            return rc
    _report_success(
        "build",
        f"{len(subprojects)} subprojects",
        time.monotonic() - started,
    )
    return 0


def _build_project_directory(directory: Path) -> int:
    """Build one project directory, pinning the target its defaults select.

    A `linux` project is pinned to the `linux` target and builds into
    `build_linux`; everything else builds into `build_esp32s3`. The analyzer
    define is passed explicitly so a previous analyzer run cannot stick in
    the CMake cache.
    """
    define = _analyzer_define(False)
    target = _project_target(directory)
    relative = _repo_relative(directory)
    build_dir = TEST_BUILD_DIR if target == "linux" else FW_BUILD_DIR
    if target == "linux" and _needs_set_target(directory / build_dir, target):
        rc = run_task(
            _idf(relative, build_dir, define, "--preview",
                 "set-target", "linux"),
            f"set-target {relative}",
        )
        if rc != 0:
            return rc
    return run_task(
        _idf(relative, build_dir, define, "build"), f"build {relative}"
    )


def _analyze_project_directory(directory: Path) -> int:
    """Analyze one project directory without building or linking it.

    The analyzer owns a dedicated build tree (see `_analyzer_build_dir`), so
    reconfiguring it with `-DTHERMO_GCC_ANALYZER=ON` cannot disturb a normal
    build. `reconfigure` refreshes that tree's `compile_commands.json`; the
    driver then replays only the analyzer's compile commands with their output
    redirected to the null device. A `linux` project still needs its target
    pinned first, just as a build does. The tree is reused between runs, so
    only its configuration is refreshed.
    """
    target = _project_target(directory)
    relative = _repo_relative(directory)
    build_dir = _analyzer_build_dir(target)
    define = _analyzer_define(True)
    if target == "linux" and _needs_set_target(directory / build_dir, target):
        rc = run_task(
            _idf(relative, build_dir, define, "--preview",
                 "set-target", "linux"),
            f"set-target {relative}",
        )
        if rc != 0:
            return rc
    rc = run_task(
        _idf(relative, build_dir, define, "reconfigure"),
        f"analyze configure {relative}",
    )
    if rc != 0:
        return rc
    # The driver prints findings only, so its whole report is the failure.
    return run_task(
        _analyzer_command(directory / build_dir),
        f"analyze {relative}",
        _filter_all,
    )


def _build_project(directory: str) -> int:
    """Build the project at a repo-relative `directory`. No container hop."""
    return _build_project_directory(REPO_ROOT / directory)


def _build_project_directories(directories: list[Path]) -> int:
    """Build the project directories in order. No container hop."""
    started = time.monotonic()
    for directory in directories:
        rc = _build_project_directory(directory)
        if rc != 0:
            return rc
    _report_success(
        "build", _project_count(directories), time.monotonic() - started
    )
    return 0


def _plural(count: int, noun: str) -> str:
    """`1 file`, `2 files`: the count detail of a summary line. Pure."""
    ending = "" if count == 1 else "s"
    return f"{count} {noun}{ending}"


def _project_count(directories: list[Path]) -> str:
    """The `N project(s)` detail of a build summary. Pure (testable)."""
    return _plural(len(directories), "project")


def _analyze_project_directories(directories: list[Path]) -> int:
    """Analyze the project directories in order. No container hop."""
    started = time.monotonic()
    for directory in directories:
        rc = _analyze_project_directory(directory)
        if rc != 0:
            return rc
    _report_success(
        "build --analyzer",
        _project_count(directories),
        time.monotonic() - started,
    )
    return 0


def _build_directories(directories: list[Path]) -> list[Path] | None:
    """The project directories a `build` selection names, in layer order.

    Every ESP-IDF project discovered at or under each argument is selected. An
    argument that contains none prints an error and returns None.
    """
    projects: list[Path] = []
    for directory in directories:
        found = [
            project.directory
            for project in _espidf_projects_under(directory)
        ]
        if not found:
            print(
                f"No ESP-IDF projects in or under "
                f"'{_repo_relative(directory)}'.",
                file=sys.stderr,
            )
            return None
        for project in found:
            if project not in projects:
                projects.append(project)
    return _ordered_by_layer(projects)


def cmd_build(arguments: list[str], analyzer: bool = False) -> int:
    """Build every ESP-IDF project in a directory, starting from the cwd.

    `build`                    → every project from the current directory
    `build .`                  → the same, spelled explicitly
    `build mcgowan`            → just the ESP32-S3 firmware, analyzer off
    `build components/utility` → every project in or under that directory
    `build --analyzer`         → analyze every selected project statically
    `build --analyzer=false`   → explicitly off (the default)

    With no directory, the current directory is used; a caller outside the
    repository is an error. The projects under a directory are discovered on
    disk (see `_discover_projects`), so a new ESP-IDF project needs no entry
    here.

    A directory that has no ESP-IDF project at or under it cannot run the
    command, so the report names it, its parent is tried instead, and the
    climb repeats until one has a project (see `_escalated_directories`).
    `dev.py build .` in a component directory therefore builds the closest
    enclosing tree that does have a project, and the climb ends at the
    repository root; a root with no project at all is a bug in this script.

    Selected projects are processed from the lowest platform layer to the
    highest (see `_ordered_by_layer`); the order inside one layer follows the
    `platform_layers` walk order.

    With `--analyzer`, the selected projects are configured with the analyzer
    flag and their compile databases are replayed through `gcc_analyzer.py`:
    GCC runs to assembly in `/dev/null`, so the check produces no objects and
    never links. It does not use the root aggregator; normal builds still do.
    """
    directories = _start_directories(arguments)
    if directories is None:
        return 1
    change_to_container(_project_container_arguments("build", directories,
                                                     analyzer))
    escalated = _escalated_directories(
        directories, _espidf_projects_under, "ESP-IDF projects"
    )
    if escalated is None:
        return 1
    directories = _ordered_by_layer(escalated)
    rc = _ensure_submodules()
    if rc != 0:
        return rc
    projects = _build_directories(directories)
    if projects is None:
        return 1
    if not _stability_suite_enabled(directories):
        projects = [
            project
            for project in projects
            if _repo_relative(project) != ESP_IDF_STABILITY_DIR
        ]
    if analyzer:
        return _analyze_project_directories(projects)
    if directories == [REPO_ROOT]:
        # The whole tree, however it was reached: one CMake build over the
        # root aggregator.
        return _build_all()
    return _build_project_directories(projects)


def _flash_command_selection(directory: str | None) -> FlashBinary | None:
    """Resolve DIRECTORY and select its one flashable binary, or report.

    DIRECTORY defaults to the caller's working directory. It is resolved
    before the container hop, so a directory outside the repository is
    rejected without starting a container. Pure apart from reads and the
    selection's reports (testable).
    """
    directories = _start_directories(
        [] if directory is None else [directory]
    )
    if directories is None:
        return None
    return _flash_selection(directories[0])


def _enter_flash_command(
    command: str, directory: str | None
) -> FlashBinary | None:
    """Select the binary for `command` and enter the container for it.

    The selection runs first, so an ambiguous or empty directory is reported
    on the host and no container starts. The chosen build directory then
    travels as its container path, so re-running the command there cannot
    select a different tree. Pure apart from the hop (testable).
    """
    selected = _flash_command_selection(directory)
    if selected is None:
        return None
    change_to_container([command, _container_path(selected.build_directory)])
    return selected


def cmd_flash(directory: str | None = None) -> int:
    """Flash and monitor the one ESP32 build tree at or under DIRECTORY.

    DIRECTORY is searched recursively and defaults to the current directory.
    A directory without a binary climbs to its enclosing ESP-IDF project, so
    `mcgowan/src` flashes the firmware; several matches are listed instead of
    guessed, and naming one project or build directory chooses it. A `linux`
    or analyzer build tree is never flashable. Ctrl+] exits the monitor.
    """
    selected = _enter_flash_command("flash", directory)
    if selected is None:
        return 1
    print(f"flash: {_repo_relative(selected.elf)}")
    # Name the port explicitly: the board exposes a USB-JTAG port as well as
    # the console port, and autodetection may pick the wrong one.
    port = _configured_port()
    rc = run(_idf(
        _repo_relative(selected.project),
        selected.build_directory.name,
        "flash", "monitor",
        port=port,
    ))
    if rc != 0:
        print(_serial_conflict_hint(port), file=sys.stderr)
    return rc


def cmd_monitor(directory: str | None = None) -> int:
    """Attach the monitor to the one ESP32 build tree at or under DIRECTORY.

    DIRECTORY selects the binary exactly as it does for `flash` (see
    `cmd_flash`); nothing is written to the board. Ctrl+] exits the monitor.
    """
    selected = _enter_flash_command("monitor", directory)
    if selected is None:
        return 1
    print(f"monitor: {_repo_relative(selected.elf)}")
    port = _configured_port()
    rc = run(_idf(
        _repo_relative(selected.project),
        selected.build_directory.name,
        "monitor",
        port=port,
    ))
    if rc != 0:
        print(_serial_conflict_hint(port), file=sys.stderr)
    return rc


def cmd_menuconfig() -> int:
    """Interactive Kconfig UI; edits sdkconfig (generated from defaults)."""
    change_to_container()
    return run(_idf(FIRMWARE_DIR, FW_BUILD_DIR, "menuconfig",
                    port=_configured_port()))


def cmd_debug(
    directory: str | None = None,
    server: bool = False,
    build: bool = False,
    flash: bool = True,
) -> int:
    """Debug the one ESP-IDF project at or under DIRECTORY (default: here).

    Resolves the board's USB-Serial/JTAG device, prints the
    `ESP32_DEBUG_PORT` value it uses, and optionally builds and flashes the
    project. By default an interactive gdb session opens stopped at
    app_main. `--server` instead leaves OpenOCD serving an IDE on port 3333,
    with the target stopped at app_main, until Ctrl+C.

        scripts/dev.py debug mcgowan
        scripts/dev.py debug --server mcgowan
        scripts/dev.py debug --no-flash --build

    `--build/--no-build` and `--flash/--no-flash` are last-one-wins; the
    default is to flash but not build, so the session matches the board.
    """
    resolved, error = _debug_directory(directory)
    if resolved is None:
        print(f"debug: {error}", file=sys.stderr)
        return 1
    relative = _repo_relative(resolved)

    if not is_in_container():
        # The container starts in /project, so the resolved directory has to
        # travel as an argument rather than as the caller's working directory.
        trailing = ["debug"]
        if server:
            trailing.append("--server")
        trailing.append("--build" if build else "--no-build")
        trailing.append("--flash" if flash else "--no-flash")
        trailing.append(relative)
        change_to_container(trailing)

    port, error = _select_debug_port(
        os.environ.get(DEBUG_PORT_ENV), _debug_ports()
    )
    if port is None:
        print(f"debug: {error}", file=sys.stderr)
        return 1
    print(
        f"debug: {DEBUG_PORT_ENV}={port.path} "
        f"(USB serial {port.serial})"
    )

    project, error = _single_debug_project(
        _debug_projects(resolved), resolved
    )
    if project is None:
        print(f"debug: {error}", file=sys.stderr)
        return 1
    project_dir = _repo_relative(project.directory)
    print(f"debug: project {project_dir} ({project.target})")

    if _port_is_listening(DEBUG_GDB_PORT):
        print(
            f"debug: gdb port {DEBUG_GDB_PORT} is already in use; another "
            "debug session is still running. Quit its gdb (quit or Ctrl+D) "
            "or stop `debug --server` with Ctrl+C, then retry.",
            file=sys.stderr,
        )
        return 1

    if build:
        rc = _ensure_submodules()
        if rc != 0:
            return rc
        rc = _build_project_directory(project.directory)
        if rc != 0:
            return rc

    # Flash over the console port when one is configured; otherwise over
    # the USB-JTAG port, which is known here and always unambiguous.
    flash_port = _configured_port() or port.path
    if flash:
        rc = run(_idf(relative, FW_BUILD_DIR, "flash", port=flash_port))
        if rc != 0:
            print(_serial_conflict_hint(flash_port), file=sys.stderr)
            return rc

    elf = _project_elf(project)
    if not elf.is_file():
        print(
            f"debug: {_repo_relative(elf)} does not exist; run "
            f"`scripts/dev.py debug --build {relative}` first",
            file=sys.stderr,
        )
        return 1

    process = subprocess.Popen(
        _debug_openocd_command(project.target, port.serial),
        env=_run_env(),
        cwd=REPO_ROOT,
        # Keep the terminal's Ctrl+C away from OpenOCD: in interactive mode it
        # means "interrupt the target" and must not end the debug server.
        start_new_session=True,
    )
    gdb = _debug_gdb_tool(project.target)
    try:
        if not _wait_for_debug_server(process):
            print(
                "debug: OpenOCD did not start; is another session holding "
                f"port {DEBUG_GDB_PORT}?",
                file=sys.stderr,
            )
            return 1
        if not server:
            print(
                "debug: gdb is attached; `quit` (or Ctrl+D) ends the "
                "session and releases the board, while Ctrl+C only "
                "interrupts the target"
            )
            return _run_interactive_gdb(
                _debug_gdb_command(gdb, elf, _project_gdbinit(elf))
            )
        rc = run(
            _debug_server_gdb_command(gdb, elf),
            timeout=DEBUG_APP_MAIN_TIMEOUT,
        )
        if rc != 0:
            return rc
        print(
            f"debug: target stopped at app_main; OpenOCD serves gdb on "
            f":{DEBUG_GDB_PORT}. Attach the IDE, or press Ctrl+C to stop."
        )
        return process.wait()
    except KeyboardInterrupt:
        return 130
    finally:
        _stop_process(process)


def _run_suites(suites: list[tuple[Path, str]]) -> int:
    """Build and run the host test suites named by `(directory, elf)` pairs.

    No container hop; assumes it is already running inside the dev container.
    Each suite is pinned to `linux`, built, and its ELF run; the first failing
    suite stops the run with a non-zero status. `set-target` runs only for a
    tree that is not configured for `linux` yet, so a repeat run does not
    discard ninja's dependency log and recompile every source.
    """
    rc = _ensure_submodules()
    if rc != 0:
        return rc
    assert suites, "no host test suites selected"
    started = time.monotonic()
    for directory, elf in suites:
        relative = _repo_relative(directory)
        steps: list[tuple[list[str], str, Callable[[list[str]], list[str]]]]
        steps = []
        if _needs_set_target(directory / TEST_BUILD_DIR, "linux"):
            steps.append((
                _idf(relative, TEST_BUILD_DIR, "--preview",
                     "set-target", "linux"),
                f"test-linux set-target {relative}",
                _filter_ninja_failure,
            ))
        steps.append((
            _idf(relative, TEST_BUILD_DIR, "build"),
            f"test-linux build {relative}",
            _filter_ninja_failure,
        ))
        steps.append((
            [f"./{relative}/{TEST_BUILD_DIR}/{elf}"],
            f"test-linux {relative}",
            _filter_unity_failure,
        ))
        for cmd, label, failure_filter in steps:
            rc = run_task(cmd, label, failure_filter)
            if rc != 0:
                if not _quiet():
                    print(
                        f"FAILED: host tests '{relative}'", file=sys.stderr
                    )
                return 1

    if _quiet():
        _report_success(
            "test-linux", _plural(len(suites), "suite"),
            time.monotonic() - started,
        )
    else:
        print(
            "SUCCESS: host tests passed "
            f"({', '.join(_repo_relative(d) for d, _ in suites)})"
        )
    return 0


def _test_projects(
    directories: list[Path], root: Path = REPO_ROOT
) -> list[Project] | None:
    """The host test projects a `test` selection names, in layer order. Pure.

    No directories means every suite in the repository. Each directory
    contributes every host test project at or under it. A directory that
    contributes no suite prints an error and returns None.
    """
    if not directories:
        return _host_test_projects_under(root, root)
    projects: list[Project] = []
    for directory in directories:
        found = _host_test_projects_under(directory, root)
        if not found:
            print(
                f"No host (`linux`) test projects in or under "
                f"'{_repo_relative(directory)}'.",
                file=sys.stderr,
            )
            return None
        for project in found:
            if project not in projects:
                projects.append(project)
    return _ordered_by_layer(
        projects, root, lambda project: project.directory
    )


def cmd_test_linux(arguments: list[str] | None = None) -> int:
    """Run the host (`linux`) test suites from the current directory.

    A host test suite is every `linux`-target ESP-IDF project under a `tests/`
    directory (`_host_test_projects_under`), so a new suite is picked up
    without touching this command. With no directory, the current directory
    is used (a caller outside the repository is an error). Suites run in
    platform-layer order, lowest first:
    `cd components/utility && dev.py test-linux` runs the utility suite, and
    `dev.py test-linux .` from the root runs every suite. The aggregate the
    pre-commit hook and CI call.

    A directory with no host suite at or under it cannot run the command, so
    its parent is tried instead, up to the repository root (see
    `_escalated_directories`); the climb is decided by whether suites exist
    there, not by the exit status of a suite that ran.
    """
    directories = _start_directories(arguments or [])
    if directories is None:
        return 1
    change_to_container(
        _project_container_arguments("test-linux", directories)
    )
    escalated = _escalated_directories(
        directories, _host_test_projects_under, "host (`linux`) test projects"
    )
    if escalated is None:
        return 1
    projects = _test_projects(escalated)
    if projects is None:
        return 1
    if not _stability_suite_enabled(escalated):
        projects = [
            project
            for project in projects
            if _repo_relative(project.directory) != ESP_IDF_STABILITY_DIR
        ]
    return _run_suites([
        (project.directory, f"{project.name}.elf") for project in projects
    ])


def _on_target_test_projects_under(
    directory: Path, root: Path = REPO_ROOT
) -> list[Project]:
    """Non-`linux` test projects at or under `directory`, in layer order.

    An on-target test is an ESP-IDF project that targets a chip and lives under
    a `tests/` directory, so host applications such as `donny` and the
    firmware are excluded just as they are for `test-linux`.
    """
    projects: list[Project] = []
    for project in _discover_projects(directory):
        if project.target == "linux":
            continue
        try:
            relative = project.directory.resolve().relative_to(root.resolve())
        except ValueError:
            continue
        if TEST_PROJECT_DIRS.intersection(relative.parts):
            projects.append(project)
    return _ordered_by_layer(
        projects, root, lambda project: project.directory
    )


def _on_target_projects(
    directories: list[Path], root: Path = REPO_ROOT
) -> list[Project] | None:
    """The on-target test projects a `test-esp32` selection names, or None.

    No directories means the repository root. A directory that contributes no
    on-target test prints an error and returns None.
    """
    if not directories:
        return _on_target_test_projects_under(root, root)
    projects: list[Project] = []
    for directory in directories:
        found = _on_target_test_projects_under(directory, root)
        if not found:
            print(
                f"No on-target (`esp32`) test projects in or under "
                f"'{_repo_relative(directory)}'.",
                file=sys.stderr,
            )
            return None
        for project in found:
            if project not in projects:
                projects.append(project)
    return _ordered_by_layer(
        projects, root, lambda project: project.directory
    )


def cmd_test_esp32(arguments: list[str] | None = None) -> int:
    """Build, flash, and run the on-target tests from the current directory.

    Every non-`linux` ESP-IDF project under a `tests/` directory is built and
    then run through its `test.py` driver, which drives the board (flash,
    serial log, sentinel). With no directory, the current directory is used;
    a caller outside the repository is an error. Projects run from the lowest
    platform layer to the highest. `ESP32_PORT` selects the board.

    A directory with no on-target test at or under it cannot run the command,
    so its parent is tried instead, up to the repository root (see
    `_escalated_directories`).
    """
    directories = _start_directories(arguments or [])
    if directories is None:
        return 1
    change_to_container(
        _project_container_arguments("test-esp32", directories)
    )
    escalated = _escalated_directories(
        directories, _on_target_test_projects_under,
        "on-target (`esp32`) test projects",
    )
    if escalated is None:
        return 1
    directories = escalated
    projects = _on_target_projects(directories)
    if projects is None:
        return 1
    rc = _ensure_submodules()
    if rc != 0:
        return rc
    started = time.monotonic()
    for project in projects:
        relative = _repo_relative(project.directory)
        script = project.directory / "test.py"
        if not script.is_file():
            print(
                f"test-esp32: '{relative}' has no test.py driver.",
                file=sys.stderr,
            )
            return 1
        # Building first separates a compile failure from a test failure; the
        # driver's own `idf.py flash` then finds the tree up to date.
        rc = _build_project_directory(project.directory)
        if rc != 0:
            return rc
        rc = run_task(
            [sys.executable, str(script)],
            f"test-esp32 {relative}",
            _filter_unity_failure,
        )
        if rc != 0:
            return rc
    _report_success(
        "test-esp32", _plural(len(projects), "suite"),
        time.monotonic() - started,
    )
    return 0


def cmd_test_spreadsheet() -> int:
    """Run the spreadsheet receiver's pure-logic tests under Node.

    The receiver's decisions (validation, duplicate detection, ordering, and
    column placement) live in `spreadsheet/src/logic.js` with no Google
    dependency, so Node's built-in test runner exercises them in the container
    without a sheet, a script project, or an Apps Script login. The files that
    talk to the sheet are exercised by `dev.py update spreadsheet actions`
    against a scratch sheet, not here.

    Always the whole `spreadsheet/` suite: it is one directory, so there is no
    selection to make.
    """
    change_to_container()
    started = time.monotonic()
    rc, lines = _capture(
        ["node", "--test", "test"], "test-spreadsheet", cwd=SPREADSHEET_DIR
    )
    if rc != 0:
        print("\n".join(lines), file=sys.stderr)
        return rc
    _report_success(
        "test-spreadsheet", _node_test_summary(lines),
        time.monotonic() - started,
    )
    return 0


def _node_test_summary(lines: list[str]) -> str:
    """The pass count from `node --test`, phrased like the other summaries.

    Node's reporter prints a final `# pass <n>` line. Anything unexpected
    falls back to naming the suite rather than pretending to count.
    """
    for line in lines:
        match = re.match(r"# pass (\d+)$", line.strip())
        if match is not None:
            return _plural(int(match.group(1)), "case")
    return "the suite"


SPREADSHEET_DIR = REPO_ROOT / "spreadsheet"


def _spreadsheet_project_id_valid(project_id: str) -> bool:
    """Whether `project_id` looks like an Apps Script project ID.

    The ID is the token in the editor URL
    `script.google.com/home/projects/<id>/edit`. It is URL-safe and far longer
    than ten characters, so validating it here turns a pasted whole URL or a
    typo into a clear message instead of a confusing clasp error.
    """
    return re.fullmatch(r"[A-Za-z0-9_-]{10,}", project_id) is not None


def _spreadsheet_deployment_url(deployment_id: str) -> str:
    """The `/exec` URL of a web-app deployment.

    The mapping is fixed, so the command can report the URL even when clasp
    answers only `Redeployed <id> @<n>`, which is what `update-deployment`
    prints.
    """
    return f"https://script.google.com/macros/s/{deployment_id}/exec"


def _spreadsheet_deployment_id(text: str) -> str | None:
    """The deployment clasp's output names, or None.

    A `list-deployments` line looks like `- AKfycb... @4 (web app)`. The
    `@HEAD` entry is skipped: it is clasp's moving alias, not the published
    deployment the firmware is configured with.
    """
    for line in text.splitlines():
        if "@HEAD" in line:
            continue
        match = re.search(r"AKfyc[A-Za-z0-9_-]+", line)
        if match is not None:
            return match.group(0)
    return None


def _spreadsheet_binding(project_id: str) -> str:
    """The `.clasp.json` binding `spreadsheet/` to a script project.

    Written at run time and git-ignored: the project belongs to whoever
    deploys, and a committed binding would let one user's deploy overwrite
    another's script project.
    """
    return json.dumps(
        {"scriptId": project_id, "rootDir": "."}, indent=2
    ) + "\n"


def _spreadsheet_connectivity(url: str) -> tuple[bool, str]:
    """GET `url` and report whether it answered the JSON success body.

    The status code is deliberately not the test: a deployment answers `302`
    to `script.googleusercontent.com`, and a rejected request answers `200`
    with an HTML page. See `doc/spreadsheet.md`.
    """
    try:
        with urllib.request.urlopen(url, timeout=60) as response:
            body = response.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as error:
        body = error.read().decode("utf-8", "replace")
    except (urllib.error.URLError, OSError) as error:
        return False, str(error)
    try:
        parsed = json.loads(body.strip())
    except ValueError:
        return False, body
    ok = (
        isinstance(parsed, dict)
        and parsed.get("ok") is True
        and set(parsed) <= {"ok", "latest"}
        and isinstance(parsed.get("latest", ""), str)
    )
    return ok, body


def cmd_update_spreadsheet_login() -> int:
    """Authenticate clasp for the spreadsheet receiver, once.

    Runs the copy-and-paste OAuth flow inside the container, because a
    forwarded port is not available there: the printed URL is opened on the
    host and the code is pasted back. The token lands in
    `~/.cache/esp32dev/clasprc.json` on the host, so it survives the
    ephemeral container; see `compose_run`.
    """
    change_to_container(["update", "spreadsheet", "login"])

    credentials = SPREADSHEET_DIR / "oauth-client.json"
    if not credentials.is_file():
        print(
            f"update spreadsheet login: {credentials.name} is missing.\n"
            "\n"
            "Create a desktop OAuth client in the Google Cloud console\n"
            "(APIs & Services > Credentials) and save its JSON there.",
            file=sys.stderr,
        )
        return 1
    if shutil.which("clasp") is None:
        print(
            "update spreadsheet login: clasp is not on PATH; rebuild the "
            "dev image",
            file=sys.stderr,
        )
        return 1
    print(
        "A URL will be printed. Open it, approve the client, then paste the\n"
        "code Google shows back here."
    )
    return run(
        ["clasp", "login", "--no-localhost", "--creds", credentials.name],
        cwd=SPREADSHEET_DIR,
    )


def cmd_update_spreadsheet_actions(project_id: str,
                                   dry_run: bool = False) -> int:
    """Push the Apps Script and update its web-app deployment.

    The deployment is updated in place, never recreated: each deployment has
    its own `/exec` URL and its own access setting, so a second deployment
    would break the URL configured in the firmware and repeat the manual
    "Who has access: Anyone" step.

    The project ID is an argument rather than a file, so nothing in the
    repository names a user's project.
    """
    if not _spreadsheet_project_id_valid(project_id):
        print(
            "update spreadsheet actions: expected the project ID from "
            "script.google.com/home/projects/<id>/edit",
            file=sys.stderr,
        )
        return 1
    trailing = ["update", "spreadsheet", "actions", project_id]
    if dry_run:
        trailing.append("--dry-run")
    change_to_container(trailing)

    binding = SPREADSHEET_DIR / ".clasp.json"
    if dry_run:
        for step in (
            f"write {_repo_relative(binding)}",
            "clasp push --force",
            "clasp update-deployment <existing>",
            "create the deployment only if there is none",
            "GET the deployment URL and require the ok JSON body",
        ):
            print(f"would {step}")
        return 0

    binding.write_text(_spreadsheet_binding(project_id), encoding="utf-8")
    rc = run(["clasp", "push", "--force"], cwd=SPREADSHEET_DIR)
    if rc != 0:
        return rc

    rc, lines = _capture(
        ["clasp", "list-deployments"],
        "list-deployments",
        cwd=SPREADSHEET_DIR,
    )
    if rc != 0:
        print("\n".join(lines), file=sys.stderr)
        return rc
    existing = _spreadsheet_deployment_id("\n".join(lines))
    if existing is None:
        rc, lines = _capture(
            ["clasp", "create-deployment", "--description", "dev.py deploy"],
            "create-deployment",
            cwd=SPREADSHEET_DIR,
        )
    else:
        rc, lines = _capture(
            ["clasp", "update-deployment", existing,
             "--description", "dev.py deploy"],
            "update-deployment",
            cwd=SPREADSHEET_DIR,
        )
    if rc != 0:
        print("\n".join(lines), file=sys.stderr)
        return rc
    deployment = existing or _spreadsheet_deployment_id("\n".join(lines))
    if deployment is None:
        print(
            "update spreadsheet actions: clasp named no deployment",
            file=sys.stderr,
        )
        return 1

    print(f"Deployment {deployment}")
    url = _spreadsheet_deployment_url(deployment)
    print(f"GET  {url}")
    print(f"POST {url}")
    print(
        "Editor "
        f"https://script.google.com/home/projects/{project_id}/edit"
    )
    if existing is None:
        print(
            "Set Deploy > Manage deployments > Who has access: Anyone, then "
            "re-run the connectivity check."
        )

    ok, body = _spreadsheet_connectivity(url)
    if ok:
        print("Connectivity: ok")
        return 0
    print(f"Connectivity: failed: {body[:200]}", file=sys.stderr)
    if "time zone" in body:
        print(
            "Fix the sheet's File > Settings > Time zone (it must be UTC).",
            file=sys.stderr,
        )
    elif "ok" not in body:
        print(
            "If the body is Google's HTML, set Deploy > Manage deployments >\n"
            "Who has access: Anyone.",
            file=sys.stderr,
        )
    return 1


def cmd_ci_skip(base: str, head: str) -> int:
    """Report whether CI can skip the expensive steps for a change.

    Prints one GitHub-output line, `skip_heavy=true` or `skip_heavy=false`,
    and always exits 0: `false` means the caller runs every check, which is a
    normal outcome rather than a failure. An undeterminable diff also prints
    `false`, so a new branch or force-push never skips the checks.

    Host-only: CI calls it on the runner, and it only inspects the git
    history, so the container hop would add nothing.
    """
    if is_in_container():
        print(
            "ci-skip: refusing to run inside the dev container.\n"
            "\n"
            "Run it on the host:  ./scripts/dev.py ci-skip --base <sha> "
            "--head <sha>",
            file=sys.stderr,
        )
        return 1
    changed = _changed_files(base, head)
    skip = changed is not None and ci_irrelevant_only(changed)
    print(f"skip_heavy={'true' if skip else 'false'}")
    return 0


def cmd_self_check() -> int:
    """Run the host-side unit tests for this script (stdlib `unittest`).

    Exercises `dev.py`'s own helpers (e.g. the command line `shell` builds)
    with the standard-library test runner, so no container or third-party
    dependency is needed. A few probes run the *pinned dev image* in a
    throwaway container to show that `dev.py` is on its PATH, so this command
    needs a Docker daemon and the image on the host; without either, those
    probes fail and name the pull command.

    Host-only. The suite pins the decisions the *host* side makes — above all
    whether a command re-execs itself under `docker compose` — and inside the
    container none of those decisions happen, so the run would pass vacuously
    instead of testing anything. The container also has no Docker daemon, so
    the image probes could not run. The command therefore refuses to run
    there, the same way `pull` and `image` do.
    """
    if is_in_container():
        print(
            "self-check: refusing to run inside the dev container.\n"
            "\n"
            "`self-check` is a HOST-side test of dev.py itself: it pins the\n"
            "choices the host makes, such as whether a command re-execs\n"
            "itself under `docker compose`. Inside the container those\n"
            "choices never happen, so the run would pass vacuously.\n"
            "\n"
            "Run it on the host instead:\n"
            "\n"
            "    ./scripts/dev.py self-check\n"
            "\n"
            "Inside the container use `./scripts/dev.py test-linux`, which\n"
            "builds and runs every discovered ESP-IDF `linux` test suite.",
            file=sys.stderr,
        )
        return 1
    args = ["python3", "-m", "unittest"]
    if not _quiet():
        # A human at a terminal keeps the per-test progress; quiet mode drops
        # it, so the verbose flag would only enlarge a crash fallback.
        args.append("-v")
    args.extend(SELF_CHECK_MODULES)
    if not _quiet():
        return run(args)
    started = time.monotonic()
    rc, lines = _capture(args, "self-check")
    if rc != 0:
        _report_failure("self-check", rc, lines, _filter_unittest_failure)
        return rc
    _report_success(
        "self-check", _unittest_count(lines), time.monotonic() - started
    )
    return 0


def _format_scopes(arguments: list[str]) -> list[Path] | None:
    """The directories or files a format command operates on, cwd by default.

    No arguments keeps the historical behavior: start from the caller's
    current directory. With arguments, each one is a directory, a C/C++
    source, or a glob matching them (see `_parse_path_scopes`). Named scopes
    are returned in platform-layer order, lowest first.
    """
    if arguments:
        scopes = _parse_path_scopes(arguments)
        return None if scopes is None else _ordered_by_layer(scopes)
    return _start_directories([])


def cmd_format(arguments: list[str]) -> int:
    """Apply the committed .clang-format (Google base, 4-space, 80 cols).

    Each argument is a directory, a C/C++ source file, or a glob matching
    them. Files are formatted directly; a directory with no source climbs to
    its nearest parent that has one. With no argument, starts from the current
    directory; a caller outside the repository is an error. `third_party/` is
    never formatted. Sources are formatted from the lowest platform layer to
    the highest.
    """
    scopes = _format_scopes(arguments)
    if scopes is None:
        return 1
    change_to_container(_project_container_arguments("format", scopes))
    escalated = _escalated_scopes(
        scopes, _cxx_sources_under, "C/C++ sources"
    )
    if escalated is None:
        return 1
    scopes = escalated

    started = time.monotonic()
    files = source_files(scopes)
    for file in files:
        rc = run_task(
            ["clang-format", "-i", file], f"format {file}", _filter_all
        )
        if rc != 0:
            if not _quiet():
                print(f"Format failed: {file}", file=sys.stderr)
            return 1
    _report_success(
        "format", _plural(len(files), "file"), time.monotonic() - started
    )
    return 0


def cmd_format_check(arguments: list[str]) -> int:
    """Non-zero exit if any selected C/C++ source is unformatted.

    Each argument is a directory, a C/C++ source file, or a glob matching
    them. Files are checked directly; a directory with no source climbs to
    its nearest parent that has one. With no argument, starts from the current
    directory; a caller outside the repository is an error. `third_party/` is
    never checked. Sources are checked from the lowest platform layer to the
    highest.
    """
    scopes = _format_scopes(arguments)
    if scopes is None:
        return 1
    change_to_container(_project_container_arguments("format-check", scopes))
    escalated = _escalated_scopes(
        scopes, _cxx_sources_under, "C/C++ sources"
    )
    if escalated is None:
        return 1
    scopes = escalated

    started = time.monotonic()
    files = source_files(scopes)
    for file in files:
        rc = run_task(
            ["clang-format", "--dry-run", "--Werror", file],
            f"format-check {file}",
            _filter_all,
        )
        if rc != 0:
            if not _quiet():
                print(f"Format check failed: {file}", file=sys.stderr)
            return 1
    _report_success(
        "format-check", _plural(len(files), "file"),
        time.monotonic() - started,
    )
    return 0


def _tidy_compile_arguments(argv: list[str]) -> list[str]:
    """Strip the GCC-driver flags clang cannot use from one compile command.

    ESP-IDF compiles with Xtensa GCC, so the compilation database records
    flags the Espressif `clang-tidy` driver (LLVM) rejects: `-mlongcalls`,
    `-mno-target-align`, `-fstrict-volatile-bitfields`,
    `-fno-tree-switch-conversion`, `-fno-jump-tables`, `-freorder-blocks`,
    `-fanalyzer` (GCC's static analyzer; clang has no such option) and
    `-specs=...` are GCC-only, and `-fmacro-prefix-map=` is not a clang flag
    spelling clang accepts. The `-Wno-error=analyzer-...` and
    `-Wno-analyzer-...` forms configured alongside it are dropped for the same
    reason. Left in, they surface as `clang-diagnostic-error`s (or "argument
    unused" warnings, which `--warnings-as-errors` promotes).

    `argv` is the whole command line, so `argv[0]` (the compiler) is dropped:
    clang-tidy takes the driver from its own argv. The trailing source file is
    **kept**, because clang derives the compilation job from it — without one
    the driver reports "no input files" and every unit fails. Pure (no I/O), so
    it is unit-testable.
    """
    kept = []
    skip_value = False
    for token in argv[1:]:
        if skip_value:
            skip_value = False
            continue
        if token in TIDY_DROP_FLAGS_WITH_VALUE:
            skip_value = True
            continue
        if token in TIDY_DROP_FLAGS:
            continue
        if token.startswith(TIDY_DROP_FLAG_PREFIXES):
            continue
        kept.append(token)
    return kept


def _compiler_system_include_flags(
    compiler: str, args: list[str]
) -> list[str]:
    """Ask `compiler` for its system include dirs, as clang `-isystem` flags.

    clang's driver resolves `<cstdint>`, `<string>`, ... from its own resource
    directory, which has no libstdc++/newlib headers for the Xtensa target (and
    no `x86_64` multilib either). GCC does know where they are, so we ask it
    (`-E -v`) and pass the answer to clang as `-isystem`, together with
    `-nostdinc` so clang does *not* also search its own, incompatible copy.
    """
    command = [compiler, "-E", "-x", "c++", "-v",
               *[a for a in args if not a.startswith("-I")], "/dev/null"]
    result = subprocess.run(command, capture_output=True, text=True)
    match = re.search(
        r"#include <\.\.\.> search starts here:\n(.*?)\nEnd of search list",
        result.stderr,
        re.DOTALL,
    )
    if match is None:
        return []
    return [f"-isystem{line.strip()}" for line in match.group(1).splitlines()]


def _tidy_target_arguments(compiler: str, args: list[str]) -> list[str]:
    """clang flags making the analysis target match what `compiler` compiles.

    The compile database says *how* to compile but not *for what*: the target
    triple comes from the driver's name, which clang-tidy replaces with its own
    (defaulting to a host target). Taking `-dumpmachine` from the recorded
    compiler restores it — `xtensa-esp-elf` for the firmware,
    `x86_64-linux-gnu` for the `linux`-target host projects.

    `-Wno-unused-command-line-argument` keeps a stray GCC-only flag from
    failing the run: clang ignores those, and a diagnostic about the flag says
    nothing about our code.

    `-nostdinc` stops clang from *also* searching its own resource directory,
    which would shadow the compiler's headers with an incompatible copy.
    """
    machine = subprocess.run(
        [compiler, "-dumpmachine"], capture_output=True, text=True
    )
    triple = machine.stdout.strip()
    flags = ["-Wno-unused-command-line-argument"]
    if triple:
        flags.insert(0, f"--target={triple}")
    system_flags = _compiler_system_include_flags(compiler, args)
    if system_flags:
        # Only suppress clang's own search when there is something to replace
        # it with; otherwise every `<cstdint>` include would fail.
        flags.append("-nostdinc")
        flags.extend(system_flags)
    return flags


def _is_vendored(relative: Path) -> bool:
    """True when `relative` (repo-relative) lives inside a vendored submodule.

    Vendored sources are not ours to fix, so neither clang-format nor
    clang-tidy may report on them. `ROOTS` already keeps them out of the
    formatted file list (they live under `third_party/`, which is not a root);
    this is the matching guard for clang-tidy, whose input is the compile
    database and so is not limited to `ROOTS`. Pure (testable).
    """
    return any(
        relative == Path(sub) or Path(sub) in relative.parents
        for sub in SUBMODULES
    )


def _unique_tidy_units(
    compilations: list[dict],
    root: Path = REPO_ROOT,
    allow_headers: bool = False,
) -> list[dict]:
    """The C++ compilation-database entries to analyze, one per source file.

    A shared source (`components/logic/liblogic/src/payload.cpp`, most of the
    HAL) is
    compiled by three or four subprojects, so the union of their databases
    repeats it. Analyzing it once is enough, and taking the *first* occurrence
    keeps the verdict stable: the projects are listed firmware-first, so a
    shared file is checked as the chip build sees it.

    Entries outside `root` (ESP-IDF's own components, the generated
    `project_elf_src_*.c`), vendored submodule sources (see `_is_vendored`),
    and non-C++ sources are skipped. `allow_headers` is for file scopes: an
    explicitly named header gets a synthesized entry (see
    `_tidy_entry_for_file`), while directory scopes still select only real
    translation units. Pure (no I/O), so it is unit-testable.
    """
    extensions = TIDY_FILE_EXTENSIONS if allow_headers else TIDY_EXTENSIONS
    seen = set()
    units = []
    for entry in compilations:
        source = Path(entry["file"])
        if source.suffix not in extensions:
            continue
        try:
            relative = source.relative_to(root)
        except ValueError:
            continue
        if _is_vendored(relative):
            continue
        if relative in seen:
            continue
        seen.add(relative)
        units.append(entry)
    return units


def _tidy_database(units: list[dict], destination: Path) -> None:
    """Write a compilation database clang can consume for `units`.

    Each entry is rewritten from the recorded GCC command line into a
    clang-compatible one (see `_tidy_compile_arguments`) plus the target flags
    from `_tidy_target_arguments`. `-fsyntax-only` keeps clang from looking for
    an output file, since clang-tidy only needs the parse.
    """
    # The target flags depend only on the compiler and its non-`-I` arguments
    # (see `_compiler_system_include_flags`), so they are probed once per
    # distinct command line rather than once per translation unit.
    cache: dict[tuple[str, tuple[str, ...]], list[str]] = {}
    entries = []
    for unit in units:
        argv = unit.get("arguments")
        if argv is None:
            argv = shlex.split(unit["command"])
        compiler = argv[0]
        args = _tidy_compile_arguments(argv)
        key = (compiler, tuple(a for a in args if not a.startswith("-I")))
        if key not in cache:
            cache[key] = _tidy_target_arguments(compiler, args)
        entries.append({
            "directory": unit["directory"],
            "file": unit["file"],
            "arguments": ["clang++", *cache[key], "-fsyntax-only", *args],
        })
    destination.write_text(json.dumps(entries, indent=2))


def _tidy_units(directory: Path) -> list[dict] | None:
    """The C++ units of one project directory, or None if its build is missing.

    Seeds the analysis from the project's compile database, then reduces it to
    one entry per source file (see `_unique_tidy_units`).
    """
    target = _project_target(directory)
    build_dir = TEST_BUILD_DIR if target == "linux" else FW_BUILD_DIR
    database = directory / build_dir / "compile_commands.json"
    if not database.is_file():
        relative = _repo_relative(directory)
        print(
            f"clang-tidy: '{relative}' has no "
            f"{_repo_relative(database)}; "
            f"run `scripts/dev.py build {relative}` first.",
            file=sys.stderr,
        )
        return None
    return _unique_tidy_units(json.loads(database.read_text()))


def _parse_tidy_scopes(arguments: list[str]) -> list[Path] | None:
    """Resolve `clang-tidy`'s directory/file arguments, cwd by default.

    Each argument may be a directory, a C/C++ source or header, or a glob
    matching them (see `_parse_path_scopes`). Invalid arguments, and a caller
    outside the repository, print an error and return None so the caller can
    exit non-zero. With no arguments the scope is every discovered project
    from the repository root in layer order, or the caller's directory from a
    subdirectory as before.
    """
    if arguments:
        return _parse_path_scopes(arguments, extensions=TIDY_FILE_EXTENSIONS)
    directories = _start_directories([])
    if directories is None:
        return None
    if directories == [REPO_ROOT]:
        return [
            project.directory for project in _espidf_projects_under(REPO_ROOT)
        ]
    return directories


def _discover_tidy_databases(root: Path = REPO_ROOT) -> list[Path]:
    """The compile databases a directory scope may draw units from.

    Every `build_linux`/`build_esp32s3` tree under `root` (see
    `TIDY_BUILD_DIRS`), with the analyzed subprojects first and, among the
    rest, `build_linux` before `build_esp32s3`: a source file that several
    projects compile then keeps the flags of the first database that lists it.
    For the analyzed subprojects that is the firmware, as `_unique_tidy_units`
    documents; for the projects found only by a directory scope it is the host
    build, which is the variant CI runs (and the chip build of a shared test
    file can produce spurious analyzer results). Vendored submodule trees are
    skipped, and build trees (normal and analyzer) are not descended into.
    """
    projects = sorted(
        _discover_projects(root),
        key=lambda project: (
            project.directory != root / FIRMWARE_DIR,
            project.target != "linux",
            project.directory.as_posix(),
        ),
    )
    known = []
    for project in projects:
        build_dir = (
            TEST_BUILD_DIR if project.target == "linux" else FW_BUILD_DIR
        )
        database = project.directory / build_dir / "compile_commands.json"
        if database.is_file():
            known.append(database)

    found = set()
    for dirpath, dirnames, filenames in os.walk(root):
        if Path(dirpath).name in TIDY_BUILD_DIRS:
            if "compile_commands.json" in filenames:
                found.add(Path(dirpath) / "compile_commands.json")
            dirnames[:] = []
            continue
        dirnames[:] = [
            name
            for name in sorted(dirnames)
            if name not in (".git", *VENDORED_DIRS, *ANALYZER_BUILD_DIRS)
        ]
    discovered = sorted(
        found - set(known),
        key=lambda path: (path.parent.name != TEST_BUILD_DIR, str(path)),
    )
    return [*known, *discovered]


def _tidy_units_under(
    directory: Path, databases: list[Path], root: Path = REPO_ROOT
) -> list[dict]:
    """The C++ units of `databases` whose source is under `directory`.

    Entries whose source file no longer exists are skipped: a stale build tree
    (an old `build_linux` left beside sources that have since moved) would
    otherwise hand clang-tidy a path it cannot read.
    """
    compilations: list[dict] = []
    for database in databases:
        for entry in json.loads(database.read_text()):
            source = Path(entry["file"])
            if source != directory and directory not in source.parents:
                continue
            if not source.is_file():
                continue
            compilations.append(entry)
    return _unique_tidy_units(compilations, root=root)


def _tidy_compilations(databases: list[Path]) -> list[dict]:
    """Every entry in `databases`, in database order. Pure apart from reads."""
    return [
        entry
        for database in databases
        for entry in json.loads(database.read_text())
    ]


def _retarget_tidy_entry(entry: dict, file: Path) -> dict:
    """Copy `entry` so clang-tidy analyzes `file` with the same flags.

    A header is not a translation unit, so it borrows a source file's compile
    command. The trailing input in that command must be replaced by the
    header, or clang-tidy would parse the source and discard the requested
    file. Pure.
    """
    retargeted = dict(entry)
    if "arguments" in entry:
        argv = list(entry["arguments"])
        args = _tidy_compile_arguments(argv)
        if args:
            args[-1] = str(file)
        retargeted["arguments"] = [argv[0], *args]
    else:
        command = shlex.split(entry["command"])
        args = _tidy_compile_arguments(command)
        if args:
            args[-1] = str(file)
        retargeted["command"] = shlex.join([command[0], *args])
    retargeted["file"] = str(file)
    return retargeted


def _tidy_entry_for_file(
    file: Path, databases: list[Path], root: Path = REPO_ROOT
) -> dict | None:
    """The compile entry for an explicitly named source file or header.

    A translation unit must appear in a compile database: that is the only
    place its real flags, defines, and include paths are recorded. A header
    borrows flags from the closest translation unit, preferring the one with
    the same stem (e.g. `nvs.hpp` from `nvs.cpp`), then the same directory,
    then the deepest shared path. The borrowed command is retargeted to the
    header (see `_retarget_tidy_entry`).
    """
    compilations = _tidy_compilations(databases)
    for entry in compilations:
        if Path(entry["file"]).resolve() == file:
            return dict(entry)

    relative = _repo_relative(file, root)
    if file.suffix in TIDY_EXTENSIONS:
        print(
            f"clang-tidy: '{relative}' has no compile database entry; "
            "run `scripts/dev.py build` first.",
            file=sys.stderr,
        )
        return None

    candidates = [
        entry
        for entry in compilations
        if Path(entry["file"]).is_file()
        and Path(entry["file"]).suffix in TIDY_EXTENSIONS
    ]
    if not candidates:
        print(
            f"clang-tidy: no C++ compile database entry is available for "
            f"'{relative}'; run `scripts/dev.py build` first.",
            file=sys.stderr,
        )
        return None

    def rank(entry: dict) -> tuple[bool, bool, int, str]:
        source = Path(entry["file"]).resolve()
        common = 0
        for source_part, file_part in zip(source.parts, file.parts):
            if source_part != file_part:
                break
            common += 1
        return (
            source.stem != file.stem,
            source.parent != file.parent,
            -common,
            str(source),
        )

    return _retarget_tidy_entry(min(candidates, key=rank), file)


def _container_path(path: Path, root: Path = REPO_ROOT) -> str:
    """`path` as the container sees it (`/project/...`). Pure."""
    try:
        relative = path.relative_to(root)
    except ValueError:
        return path.as_posix()
    return (Path(CONTAINER_PROJECT_ROOT) / relative).as_posix()


def _project_container_arguments(
    command: str, scopes: list[Path], analyzer: bool = False
) -> list[str]:
    """The `dev.py COMMAND` arguments to re-run inside the container. Pure.

    Every directory or file becomes its container path, so a host path such
    as `/home/me/esp32_sensors/components/nvs.cpp` re-executes as
    `/project/components/nvs.cpp` whatever the caller's host working
    directory was.
    """
    arguments = [command]
    if analyzer:
        arguments.append(f"{_ANALYZER_FLAG}=true")
    arguments.extend(_container_path(scope) for scope in scopes)
    return arguments


def _tidy_container_arguments(
    scopes: list[Path], fix: bool = False
) -> list[str]:
    """The `dev.py clang-tidy` arguments to re-run inside the container.

    Directories and files become container paths (see
    `_project_container_arguments`). Pure.
    """
    arguments = _project_container_arguments("clang-tidy", scopes)
    if fix:
        arguments.insert(1, "--fix")
    return arguments


def _tidy_jobs(unit_count: int, fix: bool = False) -> int:
    """Number of parallel `run-clang-tidy` workers. Pure.

    Fix mode stays serialized: two translation units can propose edits to
    the same shared header, so parallel `-fix` runs would race on that
    file. Otherwise use one worker per available CPU, capped by the unit
    count so a small analysis does not start idle processes.
    """
    if fix:
        return 1
    return max(1, min(os.cpu_count() or 1, unit_count))


def _tidy_run_command(
    build_path: Path, jobs: int, fix: bool = False
) -> list[str]:
    """The `run-clang-tidy` argv `cmd_clang_tidy` hands to `run()`. Pure.

    `build_path` holds the rewritten `compile_commands.json`, which already
    contains exactly the deduped units to analyze, so no file arguments are
    needed: `-p` makes the tool analyze every entry in that database.

    Its own sharding (`-j`) is used instead of a pool in `dev.py`. The tool
    already fans compile-database entries out, and the diagnostics of
    separate workers may be interleaved; that is expected.

    `-fix` applies suggested fixes in place. Callers pass `jobs=1` in that
    mode (see `_tidy_jobs`); fixes are not necessarily clang-formatted, so
    run `scripts/dev.py format` afterwards.
    """
    command = [
        "run-clang-tidy",
        "-p", str(build_path),
        "-j", str(jobs),
        "-clang-tidy-binary", "clang-tidy",
        "-header-filter", _tidy_header_filter(),
        "-exclude-header-filter", _tidy_exclude_header_filter(),
        "-warnings-as-errors=*",
        "-quiet",
    ]
    if fix:
        command.append("-fix")
    return command


def cmd_clang_tidy(scopes: list[Path], fix: bool = False) -> int:
    """Static analysis (clang-tidy) over sources in directories or files.

    Every argument is a directory (`components/hal/`), a source or header
    file (`nvs.hpp`), or a glob matching them (`*/nvs.*`). A directory that is
    itself an ESP-IDF project is analyzed from that project's compile
    database; any other covers every C++ source below it, including sources
    that belong to no analyzed project (e.g.
    `components/hal/tests/esp_timer/board/`), and draws them from every
    compile database under `TIDY_BUILD_DIRS`. A named file is analyzed alone;
    a header borrows the flags of its matching translation unit (see
    `_tidy_entry_for_file`).

    Imports the ESP-IDF compile databases so clang-tidy sees the exact flags,
    defines, and include paths each file is really built with, including the
    per-project split between `hal_stub` and the real ESP-IDF drivers. Those
    databases record GCC/Xtensa flags clang cannot consume, so the entries are
    rewritten
    into a clang-compatible temporary database (see `_tidy_database`) before
    `run-clang-tidy` analyzes them. An in-CMake analyzer is not used: it would
    need the same rewrite on every build and would slow normal builds.

    Selected scopes and units are processed from the lowest platform layer to
    the highest (see `_ordered_by_layer`).

    `run-clang-tidy` shards the database entries across `-j` workers. Its
    output may be interleaved because workers write to the same terminal;
    that is expected. Nothing is auto-built: a project with no compile
    database is reported and the run fails, so CI cannot quietly analyze
    stale or partial input. Use `scripts/dev.py build` first.

    Uses the repository's `.clang-tidy`, which opts in to the check set this
    repository enforces (merged with clang-tidy's default set), and reports
    only diagnostics in this repository's own headers, not ESP-IDF's or
    libstdc++'s. Any finding is an error (`-warnings-as-errors=*`).

    With `fix`, `-fix` is passed to `run-clang-tidy` and the job count is one
    (see `_tidy_jobs`): two translation units can propose fixes to the same
    shared header, so the edits must be applied serially. Findings that
    cannot be fixed still fail the run, and the rewritten code should be
    re-formatted (`scripts/dev.py format`).
    """
    scopes = _ordered_by_layer(scopes)
    change_to_container(_tidy_container_arguments(scopes, fix))

    escalated = _escalated_scopes(
        scopes, _cxx_sources_under, "C/C++ sources"
    )
    if escalated is None:
        return 1
    scopes = _ordered_by_layer(escalated)

    rc = _ensure_submodules()
    if rc != 0:
        return rc

    units: list[dict] = []
    databases: list[Path] | None = None
    for scope in scopes:
        if scope.is_file():
            if databases is None:
                databases = _discover_tidy_databases()
            entry = _tidy_entry_for_file(scope, databases)
            if entry is None:
                return 1
            units.append(entry)
            continue
        if _project_at(scope) is not None:
            batch = _tidy_units(scope)
            if batch is None:
                return 1
            units.extend(batch)
            continue
        if databases is None:
            databases = _discover_tidy_databases()
        units.extend(_tidy_units_under(scope, databases))
    units = _unique_tidy_units(
        _ordered_by_layer(units, path_of=lambda entry: entry["file"]),
        allow_headers=any(scope.is_file() for scope in scopes),
    )

    if not units:
        print(
            "clang-tidy: no C++ sources to analyze; "
            "run `scripts/dev.py build` first.",
            file=sys.stderr,
        )
        return 1

    with tempfile.TemporaryDirectory() as tmp:
        tmp_dir = Path(tmp)
        _tidy_database(units, tmp_dir / "compile_commands.json")
        jobs = _tidy_jobs(len(units), fix)
        suffix = (
            " (applying fixes, serialized)" if fix else f" with {jobs} jobs"
        )
        if not _quiet():
            print(f"clang-tidy: analyzing {len(units)} C++ sources{suffix}")
        started = time.monotonic()
        rc = run_task(
            _tidy_run_command(tmp_dir, jobs, fix),
            "clang-tidy",
            _filter_tidy_failure,
        )
    if rc != 0:
        return rc
    _report_success(
        "clang-tidy", _plural(len(units), "source"),
        time.monotonic() - started,
    )
    return 0


def _run_steps(
    command: str, steps: list[tuple[str, Callable[[], int]]]
) -> int:
    """Run aggregate steps in order, stopping at the first failure.

    The step's own command prints its summary or failure material; this adds
    only which aggregate step failed, so an interrupted run is unambiguous.
    Returns the failing step's status, or 0 when every step passed.
    """
    for label, action in steps:
        rc = action()
        if rc != 0:
            print(f"{command}: failed at {label}", file=sys.stderr)
            return rc
    return 0


def cmd_qc() -> int:
    """Run the local quality gate over the whole repository.

    Runs, in order, `format`, `build`, `test-linux`, `test-spreadsheet`, and
    `clang-tidy`, each over the repository root, and stops at the first
    failure. It always uses the whole tree, so it behaves the same from any
    subdirectory. Run it from the host; the first step hops into the dev
    container once and the rest run there.

    The privileged `wifi test-linux` run is deliberately not included:
    `test-linux` discovers only projects under `tests/` and `unit-tests/`,
    while `wifi_hwsim` is an executable, so the privileged run would repeat
    the same suites without adding coverage.
    """
    change_to_container(["qc"])
    return _run_steps("qc", [
        ("format", lambda: cmd_format([str(REPO_ROOT)])),
        ("build", lambda: cmd_build([str(REPO_ROOT)])),
        ("test-linux", lambda: cmd_test_linux([str(REPO_ROOT)])),
        ("test-spreadsheet", cmd_test_spreadsheet),
        ("clang-tidy", lambda: cmd_clang_tidy([REPO_ROOT])),
    ])


def _tidy_header_filter() -> str:
    """Only report diagnostics in *our* headers, not ESP-IDF's or libstdc++'s.

    clang-tidy names a diagnostic by the file it lands in, and a template error
    often lands in a system header. Restricting to the repository's own
    directories keeps the signal on code we can fix.
    """
    roots = "|".join(re.escape(root) for root in ROOTS if root != "scripts")
    return rf"^{re.escape(str(REPO_ROOT))}/({roots})/"


def _tidy_exclude_header_filter() -> str:
    """Keep generated build output out of the report.

    Every build directory holds ESP-IDF's generated `config/sdkconfig.h`, and
    its macros are not ours to edit: the next build rewrites the file, so a
    fix there is lost. The header filter would otherwise report them.
    """
    build_dirs = "|".join(re.escape(name) for name in TIDY_BUILD_DIRS)
    # LLVM's regex engine (what clang-tidy uses) has no non-capturing groups,
    # so this sticks to plain ones.
    return rf"^{re.escape(str(REPO_ROOT))}/(.*/)?({build_dirs})/"


def cmd_install_hooks() -> int:
    """Activate the version-controlled git hooks in .githooks/."""
    rc = run([
        "git", "-C", str(REPO_ROOT), "config", "core.hooksPath", ".githooks"
    ])
    if rc == 0:
        hooks_dir = REPO_ROOT / ".githooks"
        hooks = sorted(
            p.name for p in hooks_dir.iterdir()
            if p.is_file() and not p.name.startswith(".")
        ) if hooks_dir.is_dir() else []
        if hooks:
            print(
                "Installed git hooks: core.hooksPath -> .githooks ("
                + ", ".join(hooks)
                + ")"
            )
        else:
            print("Installed git hooks: core.hooksPath -> .githooks")
    return rc


# Root under which the project is mounted inside the dev container. The
# `shell -C DIR` option resolves relative directories against this.
CONTAINER_PROJECT_ROOT = "/project"


def _resolve_container_directory(directory: str) -> str:
    """Resolve a `shell -C DIR` value to an absolute in-container path.

    The value is interpreted as a path *in the container*. A relative path is
    taken relative to the project mount root (e.g. `test` -> `/project/test`);
    an absolute path is used verbatim.
    """
    path = Path(directory)
    if path.is_absolute():
        return path.as_posix()
    return (Path(CONTAINER_PROJECT_ROOT) / path).as_posix()


def _build_shell_command(
    extra: list[str], directory: str | None = None
) -> list[str]:
    """Build the `bash` argv that `cmd_shell` runs.

    Pure (no I/O), so it is unit-testable without a container hop. Returns the
    full argv to hand to `run()`.

    With no `extra`, an interactive login shell is started (optionally after a
    `cd`). Otherwise the caller's arguments form a shell command line that is
    run through a login shell so PATH and the ESP-IDF environment (sourced by
    the login profile) are available and shell syntax like pipes and globs
    works: `shell ls -1d / | wc -l`.

    The arguments are joined *verbatim* (no extra quoting): `shell "echo hi |
    wc -l"` must reach bash as `echo hi | wc -l`, not as a single quoted token.
    Everything after the `-c` string is `$0`/positional, so leading-dash
    arguments are never mistaken for bash options — no `--` is needed.
    """
    # Optionally prefix a `cd` so the command (or the interactive shell) starts
    # in the requested directory.
    prefix = []
    if directory is not None:
        target = _resolve_container_directory(directory)
        prefix = ["cd", shlex.quote(target), "&&"]

    if not extra:
        if not prefix:
            return ["bash", "-l"]
        # `cd DIR && exec bash -l` keeps the login shell (and thus the sourced
        # ESP-IDF environment) while honoring the requested working directory.
        return ["bash", "-l", "-c", " ".join([*prefix, "exec", "bash", "-l"])]

    inner = " ".join([*prefix, *extra])
    return ["bash", "-l", "-c", inner]


def cmd_shell(extra: list[str], directory: str | None = None) -> int:
    """Interactive shell with the ESP-IDF environment sourced.

    With no extra arguments this starts an interactive login shell. Any
    arguments after `shell` are executed in that shell instead, e.g.:

        scripts/dev.py shell ls -1d /

    Use `-C DIR` / `--directory DIR` to change into DIR before running the
    command. DIR is a path in the container: a relative path is resolved under
    the project mount (`test` -> /project/test), an absolute path is used
    as-is:

        scripts/dev.py shell -C test ls -1
        scripts/dev.py shell -C /project/test idf.py build

    """
    change_to_container()
    return run(_build_shell_command(extra, directory))


def _compose_command(*args: str) -> list[str]:
    """The `docker compose` argv for this repository. Pure (testable)."""
    return ["docker", "compose", "-f", "docker/docker-compose.yml", *args]


def _wifi_command(extra: list[str]) -> list[str]:
    """`docker compose` argv for the opt-in WiFi service. Pure (testable).

    The service is privileged and uses host networking, so it is behind a
    compose profile and is never selected by the normal `dev` helpers. No
    `--user` is passed: the service's `user: "0:0"` lets its entrypoint
    receive the capabilities, and `docker/wifi-entrypoint.sh` then drops to
    the work tree's owner before running the command.
    """
    command = _compose_command("--profile", WIFI_SERVICE, "run", "--rm",
                               WIFI_SERVICE)
    if extra:
        command.extend(["bash", "-l", "-c", " ".join(extra)])
    return command


def cmd_wifi(extra: list[str]) -> int:
    """Run a command in the opt-in, privileged WiFi container.

    With no arguments this opens an interactive login shell in the `wifi`
    service. Arguments are joined verbatim and run through `bash -l -c`, just
    like `shell`, so pipes and shell syntax work. The container starts as
    root for its capabilities and drops to the work tree's owner, so the
    command runs as the host user. Host-only: compose is not available inside
    the container, and the profile must stay opt-in.

        scripts/dev.py wifi "idf.py -C .../wifi_hwsim build"
    """
    if is_in_container():
        print("wifi: run this on the host; inside use `shell`.",
              file=sys.stderr)
        return 1
    return run(_wifi_command(extra))


def _host_ssh_public_keys(home: Path | None = None) -> list[Path]:
    """The host files whose public keys the container's sshd accepts. Pure.

    `docker/Dockerfile` lists these same names in `AuthorizedKeysFile`, and
    `docker-compose.yml` mounts the host's `~/.ssh` read-only at the
    container's home, so an existing key needs no copying or generation.
    `authorized_keys` covers keys supplied by an agent or a non-standard file
    name; the `id_*.pub` files are the default keys `ssh` itself offers.
    """
    ssh_dir = (home or Path.home()) / ".ssh"
    return [
        ssh_dir / name
        for name in DEV_SSH_PUBLIC_KEYS
        if (ssh_dir / name).is_file()
    ]


def _ssh_remote_command(extra: list[str]) -> str:
    """The single command string `ssh` runs inside the container. Pure.

    sshd starts a session with an almost empty environment (`PATH`, `HOME`,
    `USER`, ...) rather than the container's, so the ESP-IDF locations are
    restored here before the shell runs: without `IDF_TOOLS_PATH`,
    `export.sh` looks for a virtualenv under `$HOME/.espressif` and fails.

    An interactive session then relies on the login shell's `~/.bashrc` to
    source `export.sh`, exactly as `shell` does. A command has no interactive
    shell to do that, so the script is sourced here as well, with its banner
    on stderr so the command's stdout stays clean for pipelines.

    It is the same login shell `shell` uses, starting in `/project`. SSH joins
    its command arguments with spaces, so the argv is quoted into one string
    here rather than passed as separate elements.
    """
    setup = [
        f'export IDF_TOOLS_PATH="${{IDF_TOOLS_PATH:-{DEV_IDF_TOOLS_PATH}}}"',
        f'export IDF_PATH="${{IDF_PATH:-{DEV_IDF_PATH}}}"',
    ]
    if extra:
        setup.append('{ . "$IDF_PATH/export.sh"; } >&2')

    command = _build_shell_command(extra, directory=CONTAINER_PROJECT_ROOT)
    command[-1] = " && ".join([*setup, command[-1]])
    return shlex.join(command)


def _ssh_command(port: int, extra: list[str]) -> list[str]:
    """The `ssh` argv `cmd_ssh` runs. Pure (testable).

    Host-key checking is disabled deliberately: the listener is on the host's
    loopback interface and the image bakes a fixed host key, so there is no
    remote party to verify; authentication is the developer's key. No `-i` is
    passed, so `ssh` uses the host's normal keys, config, and agent — the very
    keys the container's sshd was given through the `~/.ssh` mount.

    An interactive session (`extra` empty) allocates a TTY; a command runs
    without one, so `dev.py ssh ls -l` can be used in a pipeline.
    """
    command = [
        "ssh",
        "-p", str(port),
        "-o", "StrictHostKeyChecking=no",
        "-o", "UserKnownHostsFile=/dev/null",
        "-o", "LogLevel=ERROR",
    ]
    if not extra:
        command.append("-t")
    command.append(f"{DEV_SSH_USER}@{DEV_SSH_HOST}")
    command.append(_ssh_remote_command(extra))
    return command


def _clion_archive_candidates(home: Path | None = None) -> list[Path]:
    """CLion backend archives in the host's Downloads directory. Pure."""
    downloads = (home or Path.home()) / "Downloads"
    return sorted(downloads.glob(CLION_ARCHIVE_PATTERN))


def _sha256_file(path: Path) -> str:
    """The hex SHA-256 of a file, read in bounded chunks. Pure I/O."""
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _clion_archive_name(archive: Path, digest: str) -> str:
    """The Toolbox cache name for an archive. Pure.

    Toolbox names a downloaded archive `<first 9 sha256 hex>-<filename from
    the download URL>`; the prefix is what lets it find a cached download by
    content instead of fetching the URL again.
    """
    return f"{digest[:9]}-{archive.name}"


def _clion_archive_destination(name: str) -> str:
    """Where Toolbox looks for a downloaded archive in the container. Pure."""
    return f"{TOOLBOX_DOWNLOAD_DIR}/{name}"


def _scp_command(port: int, source: Path, destination: str) -> list[str]:
    """The `scp` argv that copies a host archive into the container. Pure.

    The flags mirror `_ssh_command`: the listener is on the host's loopback
    interface with a fixed image host key, and authentication is the host's
    own key.
    """
    return [
        "scp",
        "-P", str(port),
        "-o", "StrictHostKeyChecking=no",
        "-o", "UserKnownHostsFile=/dev/null",
        "-o", "LogLevel=ERROR",
        str(source),
        f"{DEV_SSH_USER}@{DEV_SSH_HOST}:{destination}",
    ]


def _compose_ssh_port(output: str) -> int | None:
    """The host port in `docker compose port` output, or None. Pure.

    The output is one `host:port` line (e.g. `127.0.0.1:2222`). Returning the
    published port rather than assuming `DEV_SSH_PORT` means a moved or
    explicitly chosen port still works.
    """
    for line in output.splitlines():
        _, _, port = line.strip().rpartition(":")
        if port.isdigit():
            return int(port)
    return None


def _published_ssh_port() -> int | None:
    """Ask compose which host port is published for the container's sshd."""
    result = subprocess.run(
        _compose_command(
            "port", DEV_SSH_SERVICE, str(DEV_SSH_CONTAINER_PORT)
        ),
        cwd=REPO_ROOT,
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        return None
    return _compose_ssh_port(result.stdout)


def _wait_for_ssh(port: int, seconds: float | None = None) -> bool:
    """Wait until `port` accepts a TCP connection on the host. Pure I/O."""
    deadline = time.monotonic() + (
        DEV_SSH_START_TIMEOUT_SECONDS if seconds is None else seconds
    )
    while time.monotonic() < deadline:
        try:
            with socket.create_connection((DEV_SSH_HOST, port), timeout=1):
                return True
        except OSError:
            time.sleep(0.2)
    return False


def _ensure_ssh_service() -> tuple[int, int | None]:
    """Start (or reuse) the dev container and return `(up_rc, ssh_port)`.

    Shared by `ssh` and `clion-archive`. A non-zero `up_rc` is the `docker
    compose up` return code and is returned to the caller unchanged;
    `ssh_port` is None when compose published no port or the container never
    started serving SSH, after printing the reason.
    """
    _ensure_vscode_server_host_dir()
    rc = run(_compose_command("up", "-d", DEV_SSH_SERVICE))
    if rc != 0:
        return rc, None

    port = _published_ssh_port()
    if port is None:
        print(
            "ssh: `docker compose port dev 2222` reported no published port; "
            "check docker/docker-compose.yml.",
            file=sys.stderr,
        )
        return 0, None

    if not _wait_for_ssh(port):
        # A container created before the SSH entrypoint existed does not run
        # sshd yet; ask it to start the server explicitly.
        run(_compose_command(
            "exec", "-d", DEV_SSH_SERVICE, "/usr/local/bin/dev-ssh-server"
        ))
        if not _wait_for_ssh(port):
            print(
                "ssh: the dev container is not serving SSH on port "
                f"{port}. The pinned image may predate the sshd setup; "
                "rebuild and publish a new image tag (see docker/AGENTS.md).",
                file=sys.stderr,
            )
            return 0, None
    return 0, port


def _stop_toolbox_agent(port: int) -> None:
    """Stop the Toolbox agent so it cannot overwrite a seeded archive.

    `pkill` exits 1 when nothing matched, which is not an error here. The
    agent gets a few seconds to finish a write, then SIGKILL if still alive.
    """
    pattern = shlex.quote(TOOLBOX_AGENT_REGEX)
    script = (
        f"pkill -TERM -f {pattern} || true; "
        "i=0; "
        f"while pgrep -f {pattern} >/dev/null; do "
        "i=$((i + 1)); "
        '[ "$i" -ge 20 ] && break; '
        "sleep 0.25; "
        "done; "
        f"pkill -KILL -f {pattern} || true"
    )
    run(_ssh_command(port, ["sh", "-c", script]))


def _remote_sha256(port: int, path: str) -> str | None:
    """The SHA-256 of `path` inside the container, or None on failure."""
    command = _ssh_command(port, ["sha256sum", path])
    print(command)
    result = subprocess.run(
        command, cwd=REPO_ROOT, capture_output=True, text=True
    )
    if result.returncode != 0:
        return None
    fields = result.stdout.split()
    return fields[0] if fields else None


def cmd_ssh(extra: list[str]) -> int:
    """SSH into the running dev container from the host.

    With no arguments this opens an interactive login shell; with arguments it
    runs them as a command, as the container user, from `/project`:

        scripts/dev.py ssh
        scripts/dev.py ssh ls -l

    The container is started (or reused) with `docker compose up -d dev`, and
    the command runs through a login shell, so the ESP-IDF environment is
    sourced exactly as it is for `shell`. The host's `~/.ssh` keys authenticate
    the connection; there is no separate key to manage.

    Host-only: inside the container there is nothing to connect to, so use
    `shell` there.
    """
    if is_in_container():
        print(
            "ssh: run this on the host. Inside the container use `shell`.",
            file=sys.stderr,
        )
        return 1

    if not _host_ssh_public_keys():
        print(
            "ssh: no public key found in ~/.ssh "
            f"({', '.join(DEV_SSH_PUBLIC_KEYS)}).\n"
            "Create one with: ssh-keygen -t ed25519",
            file=sys.stderr,
        )
        return 1

    rc, port = _ensure_ssh_service()
    if rc != 0:
        return rc
    if port is None:
        return 1
    return run(_ssh_command(port, extra))


def cmd_clion_archive(archive: str | None) -> int:
    """Seed the container's Toolbox cache with a local CLion backend archive.

    CLion's Remote Connections flow installs the backend through the Toolbox
    agent, which downloads a ~1.9 GB `CLion-*.tar.gz` into the container. This
    command copies an archive from the host into the exact cache path the
    agent looks for, so it installs from the local file instead of the
    network:

        scripts/dev.py clion-archive
        scripts/dev.py clion-archive ~/Downloads/CLion-2026.3.0.1.tar.gz

    With no argument it uses the only `~/Downloads/CLion-*.tar.gz`; with
    several it stops and asks for one. The Toolbox cache name is
    `<first 9 hex of sha256>-<filename>`.

    A running Toolbox agent is stopped first (an in-flight download would
    otherwise overwrite the seeded file), together with the interrupted
    download's `.tmp`/`journal` state. The copy is made as a `.part` file and
    renamed only after its remote SHA-256 matches the local one.

    Host-only, like `ssh`: it needs the host's archive, keys and scp.
    """
    if is_in_container():
        print(
            "clion-archive: run this on the host. Inside the container use "
            "`shell`.",
            file=sys.stderr,
        )
        return 1

    if not _host_ssh_public_keys():
        print(
            "clion-archive: no public key found in ~/.ssh "
            f"({', '.join(DEV_SSH_PUBLIC_KEYS)}).\n"
            "Create one with: ssh-keygen -t ed25519",
            file=sys.stderr,
        )
        return 1

    if archive is None:
        candidates = _clion_archive_candidates()
        if not candidates:
            print(
                "clion-archive: no ~/Downloads/"
                f"{CLION_ARCHIVE_PATTERN}; pass the archive path explicitly.",
                file=sys.stderr,
            )
            return 1
        if len(candidates) > 1:
            print(
                "clion-archive: several CLion archives found; pass one "
                "explicitly:",
                file=sys.stderr,
            )
            for candidate in candidates:
                print(f"  {candidate}", file=sys.stderr)
            return 1
        source = candidates[0]
    else:
        source = Path(archive).expanduser()

    if not source.is_file():
        print(f"clion-archive: {source} is not a file", file=sys.stderr)
        return 1

    print(f"clion-archive: hashing {source}")
    digest = _sha256_file(source)
    name = _clion_archive_name(source, digest)
    destination = _clion_archive_destination(name)
    part = f"{destination}.part"

    rc, port = _ensure_ssh_service()
    if rc != 0:
        return rc
    if port is None:
        return 1

    print("clion-archive: stopping the Toolbox agent")
    _stop_toolbox_agent(port)
    # An interrupted download leaves a DIRTY DiskLruCache entry; without
    # this it resumes and can replace the archive seeded below.
    run(_ssh_command(port, [
        "rm", "-f",
        f"{TOOLBOX_DOWNLOAD_DIR}/*.tmp",
        f"{TOOLBOX_DOWNLOAD_DIR}/journal",
    ]))
    run(_ssh_command(port, ["mkdir", "-p", TOOLBOX_DOWNLOAD_DIR]))

    if run(_scp_command(port, source, part)) != 0:
        return 1

    if _remote_sha256(port, part) != digest:
        run(_ssh_command(port, ["rm", "-f", part]))
        print(
            "clion-archive: the copied archive failed its SHA-256 check",
            file=sys.stderr,
        )
        return 1

    if run(_ssh_command(port, ["mv", "-f", part, destination])) != 0:
        return 1

    print(f"clion-archive: seeded {destination}")
    print(
        "Reconnect CLion; it will reuse this archive instead of downloading."
    )
    return 0


class _VscodeInstall(NamedTuple):
    """The parts of a local VS Code install that select a server archive."""

    executable: Path
    commit: str
    quality: str
    arch: str


def _vscode_version_fields(output: str) -> tuple[str | None, str | None]:
    """The commit and platform token in `code --version` output. Pure.

    The output is three lines: the version, the 40-hex commit, and the
    platform (`x64`, `arm64`, ...). Anything else is not a VS Code CLI, so the
    commit is only accepted when it has that shape.
    """
    lines = [line.strip() for line in output.splitlines() if line.strip()]
    commit = lines[1] if len(lines) > 1 else ""
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        return None, None
    arch = (
        VSCODE_ARCHITECTURES.get(lines[2].lower()) if len(lines) > 2 else None
    )
    return commit, arch


def _vscode_product_quality(product_file: Path) -> str | None:
    """The quality named by a VS Code `product.json`, or None. Pure I/O."""
    try:
        product = json.loads(product_file.read_text())
    except (OSError, ValueError):
        return None
    quality = product.get("quality")
    return quality.strip().lower() if isinstance(quality, str) else None


def _host_server_arch(machine: str | None = None) -> str | None:
    """The server archive platform for this host, or None. Pure."""
    return VSCODE_ARCHITECTURES.get((machine or platform.machine()).lower())


def _vscode_install(
    executable: str, machine: str | None = None
) -> _VscodeInstall | None:
    """Read commit, quality and arch from the VS Code at `executable`.

    `code --version` gives the commit and platform, but not the quality, which
    comes from the installation's `resources/app/product.json` (`<root>/bin/
    code` -> `<root>/resources/app/product.json`). The quality defaults to
    stable when that file cannot be read, because a stable client is what the
    repository's image and docs assume.
    """
    try:
        result = subprocess.run(
            [executable, "--version"],
            capture_output=True,
            text=True,
            timeout=30,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    if result.returncode != 0:
        return None
    commit, arch = _vscode_version_fields(result.stdout)
    arch = arch or _host_server_arch(machine)
    if commit is None or arch is None:
        return None
    root = Path(executable).resolve().parents[1]
    quality = (
        _vscode_product_quality(root / "resources" / "app" / "product.json")
        or "stable"
    )
    return _VscodeInstall(Path(executable), commit, quality, arch)


def _local_vscode_install(machine: str | None = None) -> _VscodeInstall | None:
    """The first VS Code CLI on PATH, with its commit, quality and arch."""
    for name in ("code", "code-insiders"):
        executable = shutil.which(name)
        if executable:
            install = _vscode_install(executable, machine)
            if install is not None:
                return install
    return None


def _vscode_quality(value: str) -> tuple[str, str] | None:
    """The cache folder name and URL segment for a quality. Pure."""
    return VSCODE_QUALITIES.get(value.strip().lower())


def _vscode_server_url(commit: str, arch: str, url_quality: str) -> str:
    """The commit-specific server archive URL. Pure."""
    return VSCODE_SERVER_URL.format(
        commit=commit, arch=arch, quality=url_quality
    )


def _vscode_archive_path(downloads: Path, commit: str, arch: str) -> Path:
    """The cached host tarball for one commit and platform. Pure."""
    return downloads / f"vscode-server-linux-{arch}-{commit}.tar.gz"


def _vscode_cached_server_dir(
    cache: Path, folder_quality: str, commit: str
) -> Path:
    """The CLI's cache entry for a server, whose `server/` it will reuse. Pure.

    The CLI's DownloadCache treats `<Quality>-<commit>` as present as soon as
    the directory exists, without checking its contents, so this command must
    only ever create it whole (see `cmd_vscode_archive`).
    """
    return cache / "cli" / "servers" / f"{folder_quality}-{commit}"


def _download_progress(done: int, total: int) -> str:
    """A one-line progress report for a download. Pure."""
    if total <= 0:
        return f"{done / 1e6:.1f} MB"
    return f"{done * 100 // total}% of {total / 1e6:.0f} MB"


def _download_file(url: str, destination: Path) -> int:
    """Stream `url` into `destination` through a sibling `.part` file.

    The download is renamed only once complete, so a broken transfer never
    looks like a cached archive. `dev.py` is stdlib-only, so `urllib` fetches
    the URL (following Microsoft's redirect to the CDN) rather than `curl`.
    """
    part = destination.with_name(destination.name + ".part")
    last = -1
    try:
        with urllib.request.urlopen(url, timeout=60) as response, \
                part.open("wb") as stream:
            total = int(response.headers.get("Content-Length") or 0)
            done = 0
            for chunk in iter(lambda: response.read(1 << 20), b""):
                stream.write(chunk)
                done += len(chunk)
                percent = done * 10 // total if total else 0
                if percent != last:
                    last = percent
                    print(
                        f"vscode-archive: {_download_progress(done, total)}",
                        file=sys.stderr,
                        end="\r",
                    )
        if last >= 0:
            print("", file=sys.stderr)
        os.replace(part, destination)
    except (OSError, urllib.error.URLError) as error:
        part.unlink(missing_ok=True)
        print(f"vscode-archive: download failed: {error}", file=sys.stderr)
        return 1
    return 0


def _extract_server_archive(archive: Path, payload: Path) -> int:
    """Extract a server tarball's payload into `payload`; 0 on success.

    The archive contains one `vscode-server-linux-<arch>/` directory, which is
    stripped: the CLI expects the files directly in `<entry>/server`. Members
    are checked so a malformed archive cannot write outside `payload`, and the
    tarfile data filter additionally rejects devices and escaping links.
    """
    members = []
    try:
        with tarfile.open(archive, "r:gz") as tar:
            for member in tar.getmembers():
                parts = Path(member.name).parts
                if len(parts) < 2:
                    continue  # the archive's single top-level directory
                if member.name.startswith("/") or ".." in parts:
                    raise ValueError(f"unsafe member {member.name}")
                member.name = str(Path(*parts[1:]))
                members.append(member)
            tar.extractall(payload, members=members, filter="data")
    except (OSError, tarfile.TarError, ValueError) as error:
        print(
            f"vscode-archive: cannot extract {archive.name}: {error}",
            file=sys.stderr,
        )
        return 1
    if not members:
        print(f"vscode-archive: {archive.name} is empty", file=sys.stderr)
        return 1
    return 0


def _server_archive_commit(payload: Path) -> str | None:
    """The commit recorded in an extracted server's product.json, or None."""
    try:
        product = json.loads((payload / "product.json").read_text())
    except (OSError, ValueError):
        return None
    commit = product.get("commit")
    return commit if isinstance(commit, str) else None


def cmd_vscode_archive(
    commit: str | None = None,
    quality: str | None = None,
    force: bool = False,
    home: Path | None = None,
) -> int:
    """Seed the container's VS Code server cache from a cached tarball.

    Remote-SSH and the Dev Containers extension install the server into the
    container's `~/.vscode-server`, which `docker-compose.yml` bind-mounts from
    the host so it survives container recreation. This command fills a fresh
    cache without waiting for the client's download:

        scripts/dev.py vscode-archive
        scripts/dev.py vscode-archive --force
        scripts/dev.py vscode-archive --commit <sha> --quality insider

    The commit, quality and architecture come from the `code` (or
    `code-insiders`) CLI on PATH, so the seeded server matches the client that
    will connect. `--commit` overrides the commit and `--quality` the quality;
    both are needed only when no VS Code CLI is installed.

    The archive is cached in `~/Downloads/vscode-server-linux-<arch>-<commit>
    .tar.gz` and reused on later runs. It is extracted into a staging
    directory and renamed into place only after its `product.json` names the
    requested commit, because the VS Code CLI trusts an existing cache entry
    without checking it. `--force` replaces an entry that is already there.

    Host-only, like `clion-archive`: it needs the host's Downloads directory
    and writes the host directory that is bind-mounted into the container.
    `home` overrides the host home (the tests pass a temporary one).
    """
    if is_in_container():
        print(
            "vscode-archive: run this on the host. Inside the container use "
            "`shell`.",
            file=sys.stderr,
        )
        return 1

    install = _local_vscode_install()
    if commit is None:
        if install is None:
            print(
                "vscode-archive: no VS Code CLI on PATH (code or "
                "code-insiders); install it, or pass --commit SHA.",
                file=sys.stderr,
            )
            return 1
        commit = install.commit
    commit = commit.strip().lower()
    if not re.fullmatch(r"[0-9a-f]{40}", commit):
        print(
            f"vscode-archive: {commit!r} is not a 40-hex commit",
            file=sys.stderr,
        )
        return 1

    quality_name = quality or (install.quality if install else "stable")
    resolved_quality = _vscode_quality(quality_name)
    if resolved_quality is None:
        print(
            f"vscode-archive: unknown quality {quality_name!r}; use one of "
            f"{', '.join(sorted(VSCODE_QUALITIES))}.",
            file=sys.stderr,
        )
        return 1
    folder_quality, url_quality = resolved_quality

    arch = install.arch if install else _host_server_arch()
    if arch is None:
        print(
            "vscode-archive: this host's architecture has no VS Code server "
            "(supported: x64, arm64, armhf).",
            file=sys.stderr,
        )
        return 1

    cache = _ensure_vscode_server_host_dir(home)
    if cache is None:
        return 1
    entry = _vscode_cached_server_dir(cache, folder_quality, commit)
    server = entry / "server"

    if server.is_dir() and not force:
        print(f"vscode-archive: already seeded {server}")
        print("Reconnect VS Code; it will reuse this server.")
        return 0

    downloads = (home or Path.home()) / "Downloads"
    try:
        downloads.mkdir(parents=True, exist_ok=True)
    except OSError as error:
        print(f"vscode-archive: {downloads}: {error}", file=sys.stderr)
        return 1
    archive = _vscode_archive_path(downloads, commit, arch)

    if archive.is_file():
        print(f"vscode-archive: reusing {archive}")
    else:
        url = _vscode_server_url(commit, arch, url_quality)
        print(f"vscode-archive: downloading {url}", flush=True)
        print(f"vscode-archive: saving to {archive}", flush=True)
        if _download_file(url, archive) != 0:
            return 1
        print(
            f"vscode-archive: cached {archive.name} "
            f"({archive.stat().st_size / 1e6:.0f} MB)"
        )

    if entry.exists() and not force:
        print(
            f"vscode-archive: {entry} exists but has no complete server; "
            "rerun with --force to replace it.",
            file=sys.stderr,
        )
        return 1

    staging = entry.with_name(f"{entry.name}.staging-{os.getpid()}")
    shutil.rmtree(staging, ignore_errors=True)
    try:
        (staging / "server").mkdir(parents=True)
        if _extract_server_archive(archive, staging / "server") != 0:
            return 1
        seeded = _server_archive_commit(staging / "server")
        if seeded != commit:
            print(
                f"vscode-archive: {archive.name} contains commit {seeded}, "
                f"expected {commit}; delete it to download it again.",
                file=sys.stderr,
            )
            return 1
        if not (staging / "server" / "bin" / "code-server").is_file():
            print(
                f"vscode-archive: {archive.name} has no "
                "server/bin/code-server",
                file=sys.stderr,
            )
            return 1
        # Only now discard the old entry: a failed download or extraction must
        # leave a working cache alone, because the CLI trusts what it finds.
        if entry.exists():
            shutil.rmtree(entry)
        entry.parent.mkdir(parents=True, exist_ok=True)
        os.replace(staging, entry)
    finally:
        shutil.rmtree(staging, ignore_errors=True)

    print(f"vscode-archive: seeded {server}")
    print(
        "Reconnect VS Code; it will reuse this server instead of downloading "
        "it."
    )
    return 0


def cmd_clion_compdb() -> int:
    """Merge the subprojects' compile databases for CLion's code model.

    The root CMake project is an aggregator with no C/C++ code model, so
    hovering an ESP-IDF declaration cannot reach its Doxygen comments. This
    command combines the databases that `scripts/dev.py build` writes into
    `.clion/compile_commands.json`, which CLion opens as a compilation
    database project. The first database listing a source wins: firmware,
    then the other chip projects, then the linux projects, so shared sources
    keep the ESP-IDF include paths that make tooltips work. Open that file as
    a project inside the dev container, set its project root to /project,
    and choose a container-local System toolchain.
    """
    change_to_container()

    found = _clion_databases()
    if not found:
        print(
            "clion-compdb: no compile databases found; "
            "run `scripts/dev.py build` first.",
            file=sys.stderr,
        )
        return 1

    databases = [database for _, database in found]
    entries = _merge_compilation_databases(databases)

    known = set(databases)
    for project in _discover_projects(REPO_ROOT):
        database = _project_compile_db(project)
        if database not in known:
            print(
                f"clion-compdb: no {_repo_relative(database)}; "
                f"build {_repo_relative(project.directory)} first",
                file=sys.stderr,
            )

    destination = REPO_ROOT / CLION_DB_DIRECTORY / "compile_commands.json"
    _write_compilation_database(entries, destination)
    print(
        f"clion-compdb: wrote {len(entries)} entries to "
        f"{_repo_relative(destination)}"
    )
    return 0


def _cmdline_names_clion(cmdline: str) -> bool:
    """True when a `/proc/<pid>/cmdline` string belongs to CLion. Pure.

    The arguments are NUL-separated; the search works with either separator.
    """
    text = cmdline.replace("\0", " ")
    return CLION_PROCESS_MARKER.search(text) is not None


def _local_clion_is_running(
    proc_root: Path = Path("/proc"),
    own_pid: int | None = None,
) -> bool:
    """True when a CLion IDE process is running on the host.

    Scans `/proc/<pid>/cmdline` for CLion's install path. The current process
    is skipped because it may itself be the `clion-manual-test` command.
    Unreadable entries (short-lived processes, other users) are ignored: a
    running CLion stays alive long enough to be seen.
    """
    skip_pid = os.getpid() if own_pid is None else own_pid
    try:
        entries = list(proc_root.iterdir())
    except OSError:
        return False
    for entry in entries:
        if not entry.name.isdigit() or int(entry.name) == skip_pid:
            continue
        try:
            raw = (entry / "cmdline").read_bytes()
        except OSError:
            continue
        cmdline = raw.decode("utf-8", "replace")
        if _cmdline_names_clion(cmdline):
            return True
    return False


def _launch_clion(command: str) -> int:
    """Start CLion detached on the host, without waiting for it to exit."""
    argv = shlex.split(command)
    if not argv:
        print("clion-manual-test: empty CLion launcher", file=sys.stderr)
        return 1
    try:
        subprocess.Popen(argv, cwd=REPO_ROOT, start_new_session=True)
    except OSError as error:
        print(f"clion-manual-test: could not start CLion: {error}",
              file=sys.stderr)
        return 1
    return 0


def _dev_py_command(command: str) -> int:
    """Run another `dev.py` command through its documented entry point."""
    script = REPO_ROOT / "scripts" / "dev.py"
    return run([sys.executable, str(script), command])


def _is_clion_archive_log_line(line: str) -> bool:
    """True for a Toolbox log line about the CLion backend archive. Pure."""
    lowered = line.lower()
    return "clion-" in lowered and ".tar.gz" in lowered


def _is_cached_clion_archive_line(line: str) -> bool:
    """True when a log line proves the archive came from the local cache.

    Toolbox names the cached file by checksum and logs a "will be reused"
    line that also mentions the remote URL. It then verifies the local file
    with a "Correct checksum for <cache path>" line. Neither is a download.
    """
    lowered = line.lower()
    if not _is_clion_archive_log_line(lowered):
        return False
    return (
        "will be reused as a cached previous download" in lowered
        or f"correct checksum for {TOOLBOX_DOWNLOAD_DIR.lower()}/" in lowered
    )


def _backend_download_log_verdict(stdout: str) -> tuple[bool, str]:
    """Classify a fresh Toolbox log. Pure."""
    lines = [line.strip() for line in stdout.splitlines()]
    cached = [line for line in lines if _is_cached_clion_archive_line(line)]
    downloads = [
        line
        for line in lines
        if _is_clion_archive_log_line(line)
        and not _is_cached_clion_archive_line(line)
        and re.search(r"download|fetch", line, re.IGNORECASE)
    ]
    if downloads:
        return False, (
            "Toolbox log recorded a CLion archive download: "
            + downloads[-1][:120]
        )
    if cached:
        return True, (
            "Toolbox log shows the CLion archive was reused from cache"
        )
    return False, (
        "Toolbox log has no evidence that the CLion archive was reused"
    )


def _backend_download_log_check() -> tuple[bool, str]:
    """Check the fresh Toolbox log for local reuse of the seeded archive.

    The wizard removes the container first, so this log belongs only to the
    run being tested. A seeded archive must produce a cache-reuse or local
    checksum line, not a remote download.
    """
    command = _compose_command(
        "exec", "-T", DEV_SSH_SERVICE, "cat", TOOLBOX_LOG,
    )
    result = subprocess.run(
        command, cwd=REPO_ROOT, capture_output=True, text=True,
    )
    if result.returncode != 0:
        detail = result.stderr.strip() or f"exit {result.returncode}"
        return False, f"could not read {TOOLBOX_LOG}: {detail}"

    return _backend_download_log_verdict(result.stdout)


_REMOTE_SERVER_MODE_RE = re.compile(r"serverMode,\s*(/[^,\]\s]+)")


def _opened_project_verdict(stdout: str) -> tuple[str, str]:
    """Classify the opened remote project from a Toolbox log. Pure.

    CLion remote connections started via Toolbox record `serverMode,
    <directory>` in the log. No match means the connection has not happened
    yet; a match other than `/project` is a wrong project, not a timeout.
    """
    matches = _REMOTE_SERVER_MODE_RE.findall(stdout)
    if not matches:
        return PROJECT_OPEN_PENDING, (
            "Toolbox log has no remote project directory yet."
        )

    directory = matches[-1]
    if directory == "/project":
        return PROJECT_OPEN_READY, (
            "Toolbox log shows the remote project directory `/project`."
        )

    return PROJECT_OPEN_WRONG, (
        "Toolbox log shows remote project directory "
        f"`{directory}`; expected `/project`."
    )


def _remote_project_dir_verdict(stdout: str) -> tuple[bool, str]:
    """Classify the most recent remote project directory from Toolbox log.

    The repository must be opened as `/project` so the generated `.idea`
    run/debug configurations are available. Both a missing and a wrong
    directory fail.
    """
    status, detail = _opened_project_verdict(stdout)
    if status == PROJECT_OPEN_READY:
        return True, detail
    if status == PROJECT_OPEN_PENDING:
        return False, (
            "Toolbox log has no remote project directory; connect CLion to "
            "the remote project `/project`."
        )
    return False, detail


def _opened_project_log_check() -> tuple[str, str]:
    """Poll the Toolbox log while CLion is opening the remote project."""
    command = _compose_command(
        "exec", "-T", DEV_SSH_SERVICE, "cat", TOOLBOX_LOG,
    )
    result = subprocess.run(
        command, cwd=REPO_ROOT, capture_output=True, text=True,
    )
    if result.returncode != 0:
        detail = result.stderr.strip() or f"exit {result.returncode}"
        return PROJECT_OPEN_PENDING, f"could not read {TOOLBOX_LOG}: {detail}"

    return _opened_project_verdict(result.stdout)


def _remote_project_dir_log_check() -> tuple[bool, str]:
    """Check the Toolbox log for the remote project directory in use."""
    command = _compose_command(
        "exec", "-T", DEV_SSH_SERVICE, "cat", TOOLBOX_LOG,
    )
    result = subprocess.run(
        command, cwd=REPO_ROOT, capture_output=True, text=True,
    )
    if result.returncode != 0:
        detail = result.stderr.strip() or f"exit {result.returncode}"
        return False, f"could not read {TOOLBOX_LOG}: {detail}"

    return _remote_project_dir_verdict(result.stdout)


def cmd_clion_manual_test() -> int:
    """Start CLion and guide the host-only manual tooltip check (never CI).

    Preflight checks the host, the absence of `CI`, and a CLion launcher. The
    launcher is taken from `CLION_LAUNCHER`, then PATH, then the JetBrains
    Toolbox locations. The wizard first refuses when CLion is already running
    locally, then kills and deletes the dev container (`down`), then runs `up`,
    `build`, `clion-compdb`, and `clion-run-configs`, optionally seeds a local
    backend archive, starts CLion detached, and asks for an explicit yes/no
    after each manual IDE step. Before the first prompt it polls the Toolbox
    log for the opened remote project, allowing a 10-minute wait that the user
    may extend; a wrong project fails immediately.
    """
    if is_in_container():
        print("clion-manual-test: run this on the host.", file=sys.stderr)
        return 1
    if os.environ.get("CI"):
        print("clion-manual-test: refusing to run on CI.", file=sys.stderr)
        return 1

    launcher = find_clion_launcher()
    if not launcher:
        print(
            "clion-manual-test: no CLion launcher found; "
            f"set {CLION_LAUNCHER_ENV}",
            file=sys.stderr,
        )
        return 1

    archives = _clion_archive_candidates()
    if len(archives) > 1:
        print(
            "clion-manual-test: several CLion archives found; pass one "
            "explicitly to `clion-archive`",
            file=sys.stderr,
        )
        for archive in archives:
            print(f"  {archive}", file=sys.stderr)
        return 1
    archive_path = str(archives[0]) if archives else None

    return run_manual_test(
        launcher=launcher,
        check_clion_running=_local_clion_is_running,
        stop_container=lambda: _dev_py_command("down"),
        start_container=lambda: _dev_py_command("up"),
        build=lambda: _dev_py_command("build"),
        clion_compdb=lambda: _dev_py_command("clion-compdb"),
        clion_run_configs=lambda: _dev_py_command("clion-run-configs"),
        launch_clion=_launch_clion,
        prompt=prompt_yes_no,
        archive_path=archive_path,
        seed_archive=lambda: _dev_py_command("clion-archive"),
        check_backend_log=_backend_download_log_check,
        check_remote_project_dir=_remote_project_dir_log_check,
        check_opened_project=_opened_project_log_check,
    )


# ---------------------------------------------------------------------------
# CLion CMake profile and run configuration generation
# ---------------------------------------------------------------------------

_IDF_SUBPROJECT_CALL = re.compile(
    r"_idf_subproject\(\s*([^\s)]+)\s+([^\s)]+)\s+"
    r"(build_linux|build_esp32s3)\b"
)

# Written at the top of every generated file. The long explanation behind
# these files lives in doc/CLion.md.
_CLION_CMAKE_XML_BANNER = (
    "<!--\n"
    "  Generated by scripts/dev.py clion-run-configs. Do not edit by hand.\n"
    "  See doc/CLion.md for the profile format and the regeneration rule.\n"
    "-->"
)
_CLION_RUN_CONFIG_BANNER = (
    "<!-- Generated by scripts/dev.py clion-run-configs. "
    "Do not edit by hand. -->"
)

# Profiles that are always kept in .idea/cmake.xml (firmware/chip targets and
# any other non-generated profile). Linux ELF profiles for discovered linux
# executable projects are regenerated by `clion-run-configs`.
_CLION_FIRMWARE_PROFILE = (
    '      <configuration PROFILE_NAME="Espressif ESP32-S3" ENABLED="true" '
    'CONFIG_NAME="Debug" TOOLCHAIN_NAME="Default" '
    'GENERATION_DIR="$PROJECT_DIR$/mcgowan/cmake-build-esp32s3" '
    'GENERATION_OPTIONS="-DIDF_TARGET=esp32s3 -DCMAKE_BUILD_TYPE=Debug" '
    'BUILD_OPTIONS="-j 1" />'
)

# Generic workflow run configurations. They name a `scripts/dev.py` command
# rather than CMake metadata, so this table is their only source of truth.
CLION_GENERIC_RUN_CONFIGS = (
    ("build: all", "python3 scripts/dev.py build"),
    ("shell", "python3 scripts/dev.py shell"),
    ("test-linux", "python3 scripts/dev.py test-linux"),
    ("format-check", "python3 scripts/dev.py format-check"),
)


def _clion_subproject_ids(root: Path = REPO_ROOT) -> dict[str, str]:
    """Map a subproject's repo-relative directory to its aggregate id.

    The root aggregator's `_idf_subproject(<id> <dir> <build dir> ...)` calls
    define the `<id>_build` target name CLion run configurations must use and
    name the projects the repository builds as a whole.
    """
    text = _read_text(root / "CMakeLists.txt") or ""
    return {
        match.group(2): match.group(1)
        for match in _IDF_SUBPROJECT_CALL.finditer(text)
    }


def _clion_on_target_descriptors(
    root: Path = REPO_ROOT,
) -> list[dict[str, str]]:
    """Non-`linux` projects with the metadata their flash/debug configs need.

    Every discovered non-`linux` project yields a subject (its aggregate id,
    or its CMake project name when the root aggregator does not list it) and
    its repo-relative directory. Projects are in path order for deterministic
    output.
    """
    ids = _clion_subproject_ids(root)
    descriptors: list[dict[str, str]] = []
    for project in _discover_projects(root):
        if project.target == "linux":
            continue
        rel_dir = _repo_relative(project.directory, root)
        descriptors.append({
            "subject": ids.get(rel_dir, project.name),
            "rel_dir": rel_dir,
        })
    return descriptors


def _clion_buildable_components(root: Path = REPO_ROOT) -> list[str]:
    """Top-level `components/` directories holding a discovered project.

    Discovery decides, so a header-only component (`sml`) or one with plain
    headers (`hwconfig`) gets no build button, and a new test project under a
    component adds that component's button. Name order for deterministic
    output. Pure.
    """
    components: set[str] = set()
    for project in _discover_projects(root):
        parts = _repo_relative(project.directory, root).split("/")
        if len(parts) >= 2 and parts[0] == "components":
            components.add(parts[1])
    return sorted(components)


def _clion_project_name(root: Path = REPO_ROOT) -> str:
    """The root aggregator's CMake project name. Pure apart from reads."""
    text = _read_text(root / "CMakeLists.txt") or ""
    match = _CMAKE_PROJECT_CALL.search(text)
    if match is None:
        raise ValueError("the root CMakeLists.txt has no project() call")
    return match.group(1)


def _clion_linux_generation_suffix(aggregate_id: str) -> str:
    """The `cmake-build-linux-*` directory suffix for a linux profile."""
    if aggregate_id == "test-esp_timer-stub":
        return "esp-timer-stub"
    return aggregate_id


def _clion_linux_profile_name(aggregate_id: str) -> str:
    """The CLion CMake profile name for a linux executable project."""
    if aggregate_id == "donny":
        return "Linux app (donny)"
    if aggregate_id == "test-esp_timer-stub":
        return "Host tests (esp_timer stub)"
    return f"Host tests ({aggregate_id})"


def _clion_linux_descriptors(
    root: Path = REPO_ROOT,
) -> list[dict[str, str]]:
    """Linux executable projects with their CLion/run/debug metadata.

    Each descriptor carries the information needed to write the matching
    `.idea/cmake.xml` profile and its `build:`, `run:`/`test:`, and `debug:`
    run configurations. Projects are returned in path order for deterministic
    output.
    """
    ids = _clion_subproject_ids(root)
    descriptors: list[dict[str, str]] = []
    for project in _discover_projects(root):
        if project.target != "linux":
            continue
        rel_dir = _repo_relative(project.directory, root)
        if rel_dir in PRIVILEGED_LINUX_PROJECTS:
            continue
        aggregate_id = ids.get(rel_dir, project.name)
        profile_name = _clion_linux_profile_name(aggregate_id)
        descriptors.append({
            "aggregate_id": aggregate_id,
            "project_name": project.name,
            "rel_dir": rel_dir,
            "elf_path": f"{rel_dir}/{TEST_BUILD_DIR}/{project.name}.elf",
            "target_name": f"{aggregate_id}_build",
            "profile_name": profile_name,
            "config_name": profile_name,
            "generation_dir": (
                f"$PROJECT_DIR$/{rel_dir}/cmake-build-linux-"
                f"{_clion_linux_generation_suffix(aggregate_id)}"
            ),
            "kind": "app" if aggregate_id == "donny" else "test",
        })
    return descriptors


def _clion_linux_run_config_name(descriptor: dict[str, str]) -> str:
    """The name of a linux executable's own run configuration. Pure."""
    verb = "run" if descriptor["kind"] == "app" else "test"
    return f"{verb}: {descriptor['aggregate_id']}"


def _render_linux_run_configuration(
    descriptor: dict[str, str], name: str | None = None
) -> str:
    """The XML content of a Linux ELF run/debug configuration.

    `name` overrides the configuration name, so the `debug:` sibling reuses
    the exact same body as its `run:`/`test:` configuration.
    """
    aggregate_id = descriptor["aggregate_id"]
    rel_dir = descriptor["rel_dir"]
    config_title = name or _clion_linux_run_config_name(descriptor)
    target_name = descriptor["target_name"]
    config_name = descriptor["config_name"]
    elf_path = descriptor["elf_path"]
    if descriptor["kind"] == "app":
        subject = f"the {aggregate_id} Linux ELF"
        build_comment = (
            f"  The before-launch step builds it with the root aggregator's "
            f"`{target_name}`\n"
            f"  target (`idf.py build` in {rel_dir}). RUN_PATH names\n"
            f"  the ELF explicitly: the root CMake project is "
            f"`project(... NONE)` and\n"
            f"  exposes only UTILITY targets, so no executable can be "
            f"selected as\n"
            f"  TARGET_NAME. Selecting this configuration also activates the "
            f"matching\n"
            f"  .idea/cmake.xml profile.\n"
        )
        debug_comment = (
            "  The linux app compiles with -gdwarf-4 -ggdb -O0. The CLion\n"
            "  backend runs in the same container as the ELF, so Debug works\n"
            "  with breakpoints.\n"
        )
    elif aggregate_id == "test-esp_timer-stub":
        subject = "the esp_timer host-test Linux ELF"
        build_comment = (
            f"  The before-launch step builds it with the root aggregator's\n"
            f"  `{target_name}` target (`idf.py build` in\n"
            f"  {rel_dir}). RUN_PATH names the ELF explicitly:\n"
            f"  the root CMake project is `project(... NONE)` and exposes "
            f"only UTILITY\n"
            f"  targets, so no executable can be selected as TARGET_NAME. "
            f"Selecting this\n"
            f"  configuration also activates the matching .idea/cmake.xml "
            f"profile.\n"
        )
        debug_comment = (
            "  Host tests compile with -gdwarf-4 -ggdb -Og and the CLion "
            "backend runs in\n"
            "  the same container as the ELF, so Debug works with "
            "breakpoints.\n"
        )
    else:
        subject = f"the {aggregate_id} Linux ELF"
        build_comment = (
            f"  The before-launch step builds it with the root aggregator's\n"
            f"  `{target_name}` target (`idf.py build` in\n"
            f"  {rel_dir}). RUN_PATH names the ELF explicitly:\n"
            f"  the root CMake project is `project(... NONE)` and exposes "
            f"only UTILITY\n"
            f"  targets, so no executable can be selected as TARGET_NAME. "
            f"Selecting this\n"
            f"  configuration also activates the matching .idea/cmake.xml "
            f"profile.\n"
        )
        debug_comment = (
            "  Host binaries carry -gdwarf-4 -ggdb; the simulator app and "
            "consolidated\n"
            "  driver use -O0 while the other host tests use -Og. The CLion "
            "backend runs in\n"
            "  the same container as the ELF, so Debug works with "
            "breakpoints.\n"
        )
    return (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        f"{_CLION_RUN_CONFIG_BANNER}\n"
        "<!--\n"
        f"  Run/debug {subject} inside the dev container.\n"
        "\n"
        f"{build_comment}"
        "\n"
        f"{debug_comment}"
        "-->\n"
        '<component name="ProjectRunConfigurationManager">\n'
        f'  <configuration default="false" name="{config_title}" '
        'type="CMakeRunConfiguration" factoryName="Application" '
        'REDIRECT_INPUT="false" ELEVATE="false" '
        'USE_EXTERNAL_CONSOLE="false" EMULATE_TERMINAL="false" '
        'PASS_PARENT_ENVS_2="true" '
        'PROJECT_NAME="esp32_sensors_subprojects" '
        f'TARGET_NAME="{target_name}" CONFIG_NAME="{config_name}" '
        f'RUN_PATH="$PROJECT_DIR$/{elf_path}">\n'
        '    <method v="2">\n'
        '      <option '
        'name="com.jetbrains.cidr.execution.CidrBuildBeforeRunTaskProvider'
        '$BuildBeforeRunTask" enabled="true" />\n'
        "    </method>\n"
        "  </configuration>\n"
        "</component>\n"
    )


def _render_clion_cmake_profiles(descriptors: list[dict[str, str]]) -> str:
    """The `<configuration .../>` lines for `.idea/cmake.xml`."""
    lines = [_CLION_FIRMWARE_PROFILE]
    for descriptor in descriptors:
        lines.append(
            '      <configuration '
            f'PROFILE_NAME="{descriptor["profile_name"]}" '
            'ENABLED="true" CONFIG_NAME="Debug" TOOLCHAIN_NAME="Default" '
            f'GENERATION_DIR="{descriptor["generation_dir"]}" '
            'GENERATION_OPTIONS="-DIDF_TARGET=linux '
            '-DCMAKE_BUILD_TYPE=Debug" BUILD_OPTIONS="-j 1" />'
        )
    return "\n".join(lines)


def _render_clion_cmake_xml(descriptors: list[dict[str, str]]) -> str:
    """The complete generated `.idea/cmake.xml`. Pure."""
    return (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        f"{_CLION_CMAKE_XML_BANNER}\n"
        '<project version="4">\n'
        '  <component name="CMakeSharedSettings">\n'
        "    <configurations>\n"
        f"{_render_clion_cmake_profiles(descriptors)}\n"
        "    </configurations>\n"
        "  </component>\n"
        "</project>\n"
    )


def _clion_run_config_filename(name: str) -> str:
    """CLion's file name for the run configuration called `name`. Pure.

    `&` becomes `and`, every other character outside `[A-Za-z0-9_-]` becomes
    `_`, and `__container_.xml` is appended.
    """
    slug = name.replace("&", "and")
    slug = re.sub(r"[^A-Za-z0-9_-]", "_", slug)
    return f"{slug}__container_.xml"


def _render_clion_shell_configuration(name: str, script: str) -> str:
    """The XML content of a shell-script run configuration. Pure."""
    return (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        f"{_CLION_RUN_CONFIG_BANNER}\n"
        '<component name="ProjectRunConfigurationManager">\n'
        f'  <configuration default="false" name="{name}" '
        'type="ShConfigurationType">\n'
        f'    <option name="SCRIPT_TEXT" value="{script}" />\n'
        '    <option name="INDEPENDENT_SCRIPT_PATH" value="true" />\n'
        '    <option name="SCRIPT_PATH" value="" />\n'
        '    <option name="SCRIPT_OPTIONS" value="" />\n'
        '    <option name="INDEPENDENT_SCRIPT_WORKING_DIRECTORY" '
        'value="true" />\n'
        '    <option name="SCRIPT_WORKING_DIRECTORY" '
        'value="$PROJECT_DIR$" />\n'
        '    <option name="INTERPRETER_PATH" value="/bin/bash" />\n'
        '    <option name="INTERPRETER_OPTIONS" value="" />\n'
        '    <option name="EXECUTE_IN_TERMINAL" value="true" />\n'
        '    <option name="EXECUTE_SCRIPT_FILE" value="false" />\n'
        '    <method v="2" />\n'
        "  </configuration>\n"
        "</component>\n"
    )


def _render_clion_cmake_run_configuration(
    name: str,
    profile: str,
    target: str,
    run_path: str | None = None,
    project_name: str | None = None,
) -> str:
    """The XML content of a native CMake run configuration. Pure.

    `run_path`, when given, is repo-relative and becomes `RUN_PATH`; `build:`
    configurations omit it. `project_name` defaults to the repository root's
    `project()` name.
    """
    if project_name is None:
        project_name = _clion_project_name()
    run_path_attribute = (
        f' RUN_PATH="$PROJECT_DIR$/{run_path}"'
        if run_path is not None
        else ""
    )
    return (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        f"{_CLION_RUN_CONFIG_BANNER}\n"
        '<component name="ProjectRunConfigurationManager">\n'
        f'  <configuration default="false" name="{name}" '
        'type="CMakeRunConfiguration" factoryName="Application" '
        'REDIRECT_INPUT="false" ELEVATE="false" '
        'USE_EXTERNAL_CONSOLE="false" EMULATE_TERMINAL="false" '
        'PASS_PARENT_ENVS_2="true" '
        f'PROJECT_NAME="{project_name}" TARGET_NAME="{target}" '
        f'CONFIG_NAME="{profile}"{run_path_attribute}>\n'
        '    <method v="2">\n'
        '      <option '
        'name="com.jetbrains.cidr.execution.CidrBuildBeforeRunTaskProvider'
        '$BuildBeforeRunTask" enabled="true" />\n'
        "    </method>\n"
        "  </configuration>\n"
        "</component>\n"
    )


def _clion_run_config_map(root: Path = REPO_ROOT) -> dict[str, str]:
    """Every generated run configuration, keyed by CLion's file name. Pure."""
    project_name = _clion_project_name(root)
    configs: dict[str, str] = {}

    def add(name: str, content: str) -> None:
        configs[_clion_run_config_filename(name)] = content

    for name, script in CLION_GENERIC_RUN_CONFIGS:
        add(name, _render_clion_shell_configuration(name, script))
    for component in _clion_buildable_components(root):
        name = f"build: {component}"
        add(name, _render_clion_shell_configuration(
            name, f"python3 scripts/dev.py build components/{component}"
        ))

    ids = _clion_subproject_ids(root)
    if _project_at(root / FIRMWARE_DIR) is not None:
        firmware_id = ids.get(FIRMWARE_DIR, FIRMWARE_DIR)
        add("build: mcgowan", _render_clion_cmake_run_configuration(
            "build: mcgowan",
            "Espressif ESP32-S3",
            f"{firmware_id}_build",
            project_name=project_name,
        ))

    for descriptor in _clion_on_target_descriptors(root):
        subject = descriptor["subject"]
        rel_dir = descriptor["rel_dir"]
        flash_name = f"flash: {subject}"
        add(flash_name, _render_clion_shell_configuration(
            flash_name, f"python3 scripts/dev.py flash {rel_dir}"
        ))
        debug_name = f"debug: {subject}"
        add(debug_name, _render_clion_shell_configuration(
            debug_name, f"python3 scripts/dev.py debug --server {rel_dir}"
        ))

    for descriptor in _clion_linux_descriptors(root):
        aggregate_id = descriptor["aggregate_id"]
        build_name = f"build: {aggregate_id}"
        add(build_name, _render_clion_cmake_run_configuration(
            build_name,
            descriptor["profile_name"],
            descriptor["target_name"],
            project_name=project_name,
        ))
        add(
            _clion_linux_run_config_name(descriptor),
            _render_linux_run_configuration(descriptor),
        )
        add(
            f"debug: {aggregate_id}",
            _render_linux_run_configuration(
                descriptor, f"debug: {aggregate_id}"
            ),
        )

    return configs


_CLION_PROJECT_DIR = "$PROJECT_DIR$/"


def _clion_generation_directories(content: str) -> list[str]:
    """Repo-relative GENERATION_DIR values declared in cmake.xml. Pure."""
    try:
        root = ET.fromstring(content)
    except ET.ParseError as error:
        raise ValueError(f"cmake.xml is not valid XML: {error}") from error
    directories = []
    for configuration in root.iter("configuration"):
        value = configuration.get("GENERATION_DIR") or ""
        if not value:
            continue
        if not value.startswith(_CLION_PROJECT_DIR):
            raise ValueError(
                f"cmake.xml GENERATION_DIR {value!r} is not under "
                f"{_CLION_PROJECT_DIR!r}"
            )
        directories.append(value[len(_CLION_PROJECT_DIR):])
    return directories


def _clion_excluded_directories(
    root: Path = REPO_ROOT, cmake_xml: str | None = None
) -> list[str]:
    """The directories CLion skips while analyzing the project.

    Pure apart from reads. The list combines every discovered project's
    canonical and analyzer build trees, the CMake profiles' generation
    directories, and the fixed documentation, container, vendored, and
    compilation-database trees. It is sorted and de-duplicated so the
    generated module is stable.
    """
    if cmake_xml is None:
        cmake_xml = _read_text(root / ".idea" / "cmake.xml")
    if cmake_xml is None:
        raise ValueError(".idea/cmake.xml is missing")
    excluded: set[str] = set()
    for project in _discover_projects(root):
        excluded.add(_repo_relative(_project_build_dir(project), root))
        excluded.add(
            _repo_relative(
                project.directory / _analyzer_build_dir(project.target),
                root,
            )
        )
    excluded.update(_clion_generation_directories(cmake_xml))
    excluded.update((
        ROOT_BUILD_DIR,
        "doc",
        "docker",
        "third_party",
        CLION_DB_DIRECTORY,
    ))
    return sorted(excluded)


def _render_clion_module(exclusions: Iterable[str]) -> str:
    """The generated CLion module definition. Pure."""
    lines = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        "<!--",
        "  Generated by scripts/dev.py clion-run-configs. Do not edit by "
        "hand.",
        "",
        "  CLion skips these directories during analysis. They hold",
        "  generated build output, the CLion compilation-database project,",
        "  documentation and container tooling, or vendored sources; none",
        "  is ours to analyze. The list comes from the discovered projects,",
        "  the CMake profiles in .idea/cmake.xml, and the fixed non-source",
        "  trees.",
        "-->",
        '<module classpath="CIDR" type="CPP_MODULE" version="4">',
        '  <component name="NewModuleRootManager">',
        '    <content url="file://$MODULE_DIR$">',
    ]
    for directory in sorted(set(exclusions)):
        lines.append(
            "      <excludeFolder "
            f'url="file://$MODULE_DIR$/{directory}" />'
        )
    lines.extend([
        "    </content>",
        "  </component>",
        "</module>",
        "",
    ])
    return "\n".join(lines)


def cmd_clion_run_configs() -> int:
    """Generate every CLion IDE config from repository metadata.

    Writes the complete set from scratch: `.idea/cmake.xml` (the firmware
    profile plus one per discovered `linux` project minus privileged ones),
    every `.idea/runConfigurations/*__container_.xml` configuration, and the
    `.idea/esp32_sensors.iml` module whose exclusions come from the rendered
    profiles, the discovered projects, and the fixed non-source trees. Stale
    `*__container*.xml` files are removed; files that do not match that glob
    are left alone. Nothing outside `.idea/` is touched, and the command does
    not need an existing `cmake.xml`.
    """
    descriptors = _clion_linux_descriptors(REPO_ROOT)
    try:
        cmake_xml = _render_clion_cmake_xml(descriptors)
        configs = _clion_run_config_map(REPO_ROOT)
        exclusions = _clion_excluded_directories(REPO_ROOT, cmake_xml)
    except ValueError as error:
        print(f"clion-run-configs: {error}", file=sys.stderr)
        return 1

    run_dir = REPO_ROOT / CLION_RUN_CONFIG_DIR
    run_dir.mkdir(parents=True, exist_ok=True)
    removed = 0
    for existing in sorted(run_dir.glob("*__container*.xml")):
        if existing.name not in configs:
            existing.unlink()
            removed += 1
    for filename, content in configs.items():
        (run_dir / filename).write_text(content, encoding="utf-8")

    cmake_path = REPO_ROOT / ".idea" / "cmake.xml"
    cmake_path.parent.mkdir(parents=True, exist_ok=True)
    cmake_path.write_text(cmake_xml, encoding="utf-8")

    module = REPO_ROOT / CLION_MODULE_FILE
    module.parent.mkdir(parents=True, exist_ok=True)
    module.write_text(_render_clion_module(exclusions), encoding="utf-8")

    profiles = len(descriptors) + 1
    print(
        f"clion-run-configs: wrote {profiles} CMake profile(s), "
        f"{len(configs)} run configuration(s), "
        f"{len(exclusions)} module exclusion(s)"
        + (f", removed {removed} stale file(s)" if removed else "")
        + "."
    )
    return 0


def cmd_clion_build() -> int:
    """Build the whole repository and refresh CLion's generated files.

    Runs `build`, then `clion-compdb`, then `clion-run-configs`, each over
    the repository root, and stops at the first failure. It always uses the
    whole tree, so it behaves the same from any subdirectory. Run it from
    the host; the first step hops into the dev container once and the rest
    run there.

    This is the one step to repeat after changing a build file or adding a
    linux executable: the compile databases and run configurations are
    regenerated from the build the same command just produced.
    """
    change_to_container(["clion-build"])
    return _run_steps("clion-build", [
        ("build", lambda: cmd_build([str(REPO_ROOT)])),
        ("clion-compdb", cmd_clion_compdb),
        ("clion-run-configs", cmd_clion_run_configs),
    ])


# The next word for each completed command path. A path maps to its child
# words, so `dev.py complete git remove ""` offers `stale`. Words not listed
# here have no deeper completion.
NESTED_COMPLETIONS: dict[tuple[str, ...], tuple[str, ...]] = {
    ("git",): ("remove", "ship"),
    ("git", "remove"): ("stale",),
    ("git", "remove", "stale"): ("branches",),
    ("update",): ("spreadsheet",),
    ("update", "spreadsheet"): ("actions", "login"),
}


def cmd_complete() -> int:
    """Print the words matching the completed path and prefix.

    Internal helper: the bash completion script passes every word typed after
    `dev.py`, with the current partial word last (empty when the user just
    typed a space). Returns 0 even when nothing matches (an empty candidate
    list is not an error for completion).
    """
    words = sys.argv[2:]
    prefix = words[-1] if words else ""
    path = tuple(words[:-1])
    names = NESTED_COMPLETIONS.get(path, ()) if path else COMMANDS
    for name in names:
        # Don't advertise the internal completion helper itself.
        if name == "complete":
            continue
        if name.startswith(prefix):
            print(name)
    return 0


def _staged_files(
    scopes: list[Path] | None = None, root: Path = REPO_ROOT
) -> list[str]:
    """Staged, added/copied/modified C/C++ files under `scopes`.

    With no `scopes` the historical `ROOTS` trees are scanned. Deleted files
    are skipped (`--diff-filter=ACMR`) and vendored paths are dropped. `root`
    is a parameter so the scope filter can be unit-tested against a scratch
    repository.
    """
    pathspecs = (
        tuple(_repo_relative(scope, root) for scope in scopes)
        if scopes else ROOTS
    )
    out = subprocess.run(
        (
            "git", "diff", "--cached", "--name-only", "--diff-filter=ACMR",
            "--", *pathspecs,
        ),
        cwd=root,
        capture_output=True,
        text=True,
        check=True,
    ).stdout
    return [
        line for line in out.splitlines()
        if line.endswith(EXTENSIONS) and not _is_vendored_path(line)
    ]


def _staged_blob(path: str, repo: Path = REPO_ROOT) -> bytes:
    """The exact content of `path` in the index (what a commit would record).

    `_staged_files()` only yields added/copied/modified/renamed paths, so the
    path is always in the index and `check=True` cannot fire in practice.
    """
    return subprocess.run(
        ("git", "show", f":{path}"),
        cwd=repo,
        check=True,
        capture_output=True,
    ).stdout


def _style_blob(path: str, repo: Path = REPO_ROOT) -> bytes | None:
    """Content of a clang-format style file, or None if it is being removed.

    Tracked style files are read from the index, so the temp tree mirrors the
    commit exactly rather than the working copy. A style file that is *not*
    tracked still counts: `format` honors it in the working tree, and this
    check must agree with `format` instead of silently falling back to the root
    style. One staged for deletion is not part of the commit, so it is skipped.
    """
    staged = subprocess.run(
        ("git", "show", f":{path}"),
        cwd=repo,
        capture_output=True,
    )
    if staged.returncode == 0:
        return staged.stdout
    deleted = subprocess.run(
        ("git", "diff", "--cached", "--name-only", "--diff-filter=D",
         "--", path),
        cwd=repo,
        capture_output=True,
        text=True,
        check=True,
    ).stdout
    if deleted.strip():
        return None
    return (repo / path).read_bytes()


def _style_files_for(files: list[str], root: Path = REPO_ROOT) -> list[str]:
    """Repo-relative clang-format style files that apply to `files`.

    clang-format discovers style by searching *upward* from each source file
    and stops at the first one it finds, so only the ancestors of these files
    can contribute. Walking exactly those directories keeps the search cheap
    and avoids copying the style files of unrelated trees.

    `root` is a parameter so the discovery can be unit-tested against a scratch
    tree without touching the real repository.
    """
    found = set()
    for f in files:
        for directory in Path(f).parents:
            for name in STYLE_FILE_NAMES:
                candidate = directory / name
                if (root / candidate).is_file():
                    found.add(candidate.as_posix())
    return sorted(found)


def _materialize_staged(
    files: list[str], tmp_dir: Path, repo: Path = REPO_ROOT
) -> None:
    """Write the staged (index) version of each file into a temp tree.

    We check exactly what is being committed rather than the working copy.

    The clang-format style files that apply to these files are written at the
    same relative paths, because clang-format finds style by searching upward
    from each source file. Copying only the root `.clang-format` used to hide a
    *nested* one (say `DisableFormat: true` over vendored code), so the check
    reformatted those files against the root style and rejected commits that
    `format` leaves untouched. Copying beats bind-mounting a single file, which
    fails when the parent is mounted read-only.

    `repo` is a parameter so this can be exercised against a scratch repo.
    """
    contents = [(f, _staged_blob(f, repo)) for f in files]
    for style in _style_files_for(files, repo):
        blob = _style_blob(style, repo)
        if blob is not None:
            contents.append((style, blob))
    for path, blob in contents:
        dest = tmp_dir / path
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(blob)


def _run_staged_format_check(tmp_dir: Path, files: list[str]) -> int:
    """Run clang-format on the staged copies inside `tmp_dir`.

    The paths stay repo-relative and `cwd` is the temp tree, so clang-format
    resolves each file's style from the copies `_materialize_staged` wrote.
    """
    return run_task(
        ["clang-format", *FORMAT_ARGS, *files],
        "format-check-staged",
        _filter_all,
        cwd=tmp_dir,
    )


def cmd_format_check_staged(arguments: list[str]) -> int:
    """Check only the staged C/C++ content (used by the pre-commit hook).

    Unlike `format-check`, this inspects the *index* version of the staged
    files, so it never complains about unrelated working-tree edits and always
    validates exactly what is about to be committed. A directory or file
    argument narrows the check to the staged files under it; globs work too.
    With none it starts from the current directory (the repository root for
    the git hook).
    """
    scopes = _format_scopes(arguments)
    if scopes is None:
        return 1
    change_to_container(_project_container_arguments(
        "format-check-staged", scopes))

    files = _ordered_by_layer(_staged_files(scopes))
    if not files:
        return 0

    started = time.monotonic()
    with tempfile.TemporaryDirectory() as tmp:
        tmp_dir = Path(tmp)
        _materialize_staged(files, tmp_dir)
        rc = _run_staged_format_check(tmp_dir, files)

    if rc == 0:
        _report_success(
            "format-check-staged", _plural(len(files), "file"),
            time.monotonic() - started,
        )
        return 0

    print("", file=sys.stderr)
    print(
        "format-check-staged: clang-format check FAILED — these staged files "
        "need formatting:",
        file=sys.stderr,
    )
    print("", file=sys.stderr)
    print("Fix with:  scripts/dev.py format", file=sys.stderr)
    print(
        "Or bypass (not recommended):  git commit --no-verify",
        file=sys.stderr,
    )
    return 1


COMMANDS = {
    "pull": cmd_pull,
    "image": cmd_image,
    "up": cmd_up,
    "down": cmd_down,
    "wifi": cmd_wifi,
    "submodules": cmd_submodules,
    "git": cmd_git_remove_stale_branches,
    "update": cmd_update_spreadsheet_actions,
    "clean": cmd_clean,
    "build": cmd_build,
    "flash": cmd_flash,
    "monitor": cmd_monitor,
    "debug": cmd_debug,
    "menuconfig": cmd_menuconfig,
    "test-linux": cmd_test_linux,
    "test-esp32": cmd_test_esp32,
    "test-spreadsheet": cmd_test_spreadsheet,
    "self-check": cmd_self_check,
    "ci-skip": cmd_ci_skip,
    "format": cmd_format,
    "format-check": cmd_format_check,
    "format-check-staged": cmd_format_check_staged,
    "pycodestyle": cmd_pycodestyle,
    "clang-tidy": cmd_clang_tidy,
    "qc": cmd_qc,
    "install-hooks": cmd_install_hooks,
    "shell": cmd_shell,
    "ssh": cmd_ssh,
    "clion-archive": cmd_clion_archive,
    "vscode-archive": cmd_vscode_archive,
    "clion-compdb": cmd_clion_compdb,
    "clion-manual-test": cmd_clion_manual_test,
    "clion-run-configs": cmd_clion_run_configs,
    "clion-build": cmd_clion_build,
    "complete": cmd_complete,
}


def _add_output_flags(parser: argparse.ArgumentParser) -> None:
    """Add `--quiet` / `--verbose` to a command that follows the contract.

    Both are explicit overrides of the automatic rule (see `_resolve_quiet`);
    they beat `DEV_QUIET`/`DEV_VERBOSE`, which in turn beat terminal detection.
    """
    group = parser.add_mutually_exclusive_group()
    group.add_argument(
        "--quiet",
        action="store_true",
        help="print only a one-line summary (or the failing material) even in "
             "a terminal; same as DEV_QUIET=1",
    )
    group.add_argument(
        "--verbose",
        "--no-quiet",
        dest="verbose",
        action="store_true",
        help="stream every command's output even without a terminal "
             "(`--no-quiet` is an alias); same as DEV_VERBOSE=1",
    )


def _build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="dev.py",
        description="Container task runner for the ESP32 thermometer logger.",
    )
    subparsers = parser.add_subparsers(dest="command", metavar="command")
    subparsers.required = True

    # Preserve the historical one-line order in --help output.
    for name, handler in COMMANDS.items():
        # `complete` is an internal helper invoked by the bash completion
        # script; it is handled before argparse and hidden from --help.
        if name == "complete":
            continue
        subparser = subparsers.add_parser(
            name,
            help=(handler.__doc__ or "").strip().splitlines()[0],
            description=handler.__doc__,
        )
        subparser.set_defaults(handler=handler)

    # `git` groups branch-maintenance phrases. The full command is
    # `git remove stale branches`, so each word is a real subparser: the
    # phrase is discoverable in --help, and completion can walk it.
    git_parser = subparsers.choices["git"]
    git_commands = git_parser.add_subparsers(
        dest="git_command", metavar="command"
    )
    git_commands.required = True
    remove_parser = git_commands.add_parser(
        "remove",
        help="remove repository objects",
        description="Remove repository objects.",
    )
    remove_objects = remove_parser.add_subparsers(
        dest="remove_command", metavar="object"
    )
    remove_objects.required = True
    stale_parser = remove_objects.add_parser(
        "stale",
        help="work with stale repository objects",
        description="Work with stale repository objects.",
    )
    stale_kinds = stale_parser.add_subparsers(
        dest="stale_command", metavar="kind"
    )
    stale_kinds.required = True
    branches_parser = stale_kinds.add_parser(
        "branches",
        help="delete branches merged into v0.1",
        description=cmd_git_remove_stale_branches.__doc__,
    )
    branches_parser.set_defaults(handler=cmd_git_remove_stale_branches)

    ship_parser = git_commands.add_parser(
        "ship",
        help="commit, push, and leave a pull request ready for review",
        description=cmd_git_ship.__doc__,
    )
    ship_parser.add_argument(
        "--dry-run",
        action="store_true",
        help="report the branch point, existing pull request, commits, and "
             "handover files without changing anything",
    )
    ship_parser.set_defaults(handler=cmd_git_ship)

    # `update` groups the phrases that push project state outside the
    # repository. The full command is `update spreadsheet login` or
    # `update spreadsheet actions ID`, so each word is a real subparser and
    # completion can walk the phrase, like `git remove stale branches`.
    update_parser = subparsers.choices["update"]
    update_commands = update_parser.add_subparsers(
        dest="update_command", metavar="object"
    )
    update_commands.required = True
    spreadsheet_parser = update_commands.add_parser(
        "spreadsheet",
        help="push the spreadsheet receiver's Apps Script",
        description="Push the spreadsheet receiver's Apps Script.",
    )
    spreadsheet_commands = spreadsheet_parser.add_subparsers(
        dest="spreadsheet_command", metavar="command"
    )
    spreadsheet_commands.required = True
    login_parser = spreadsheet_commands.add_parser(
        "login",
        help="authenticate clasp once, in the container",
        description=cmd_update_spreadsheet_login.__doc__,
    )
    login_parser.set_defaults(handler=cmd_update_spreadsheet_login)
    actions_parser = spreadsheet_commands.add_parser(
        "actions",
        help="push the script and update its deployment in place",
        description=cmd_update_spreadsheet_actions.__doc__,
    )
    actions_parser.add_argument(
        "project_id",
        metavar="project-id",
        help="Apps Script project ID, from the editor URL "
             "(script.google.com/home/projects/<id>/edit)",
    )
    actions_parser.add_argument(
        "--dry-run",
        action="store_true",
        help="report the steps without pushing or deploying",
    )
    actions_parser.set_defaults(handler=cmd_update_spreadsheet_actions)

    # `shell` accepts arbitrary trailing arguments to run in the container
    # shell. REMAINDER captures them verbatim (including flags and shell
    # metacharacters) so `shell ls -1d /` and `shell "echo hi | wc -l"` work.
    # The `-C/--directory` option must appear before the command (options are
    # parsed up to the first positional token, which starts the REMAINDER).
    # `build` takes optional directories (default: every project).
    build_parser = subparsers.choices["build"]
    _add_output_flags(build_parser)
    build_parser.add_argument(
        "--analyzer",
        type=_bool_value,
        default=False,
        metavar="BOOL",
        help="run GCC's analyzer (-fanalyzer) as a static check, with no "
             "object files or linking; off by default. Use `--analyzer` for "
             "on, or `--analyzer=false` for off (the value must be attached "
             "with `=`, so a following directory is not consumed)",
    )
    build_parser.add_argument(
        "directories",
        nargs="*",
        metavar="DIRECTORY",
        help="directories (every ESP-IDF project in or under one is built); "
             "omit for the current directory",
    )

    # `debug` drives the board's USB-Serial/JTAG port with OpenOCD. The two
    # flag pairs share a dest, so repeating them is allowed and the last one
    # wins (`--build --no-build` means no build).
    debug_parser = subparsers.choices["debug"]
    debug_parser.add_argument(
        "--server",
        action="store_true",
        help="leave OpenOCD serving an IDE on port 3333, with the target "
             "stopped at app_main, until Ctrl+C",
    )
    debug_parser.add_argument(
        "--build",
        dest="build",
        action="store_true",
        help="build the project before debugging (default: use the existing "
             "build)",
    )
    debug_parser.add_argument(
        "--no-build",
        dest="build",
        action="store_false",
        help="skip the build; the last of --build/--no-build wins",
    )
    debug_parser.add_argument(
        "--flash",
        dest="flash",
        action="store_true",
        help="flash the project before debugging (default)",
    )
    debug_parser.add_argument(
        "--no-flash",
        dest="flash",
        action="store_false",
        help="debug the firmware already on the board; the last of "
             "--flash/--no-flash wins",
    )
    debug_parser.set_defaults(build=False, flash=True)
    debug_parser.add_argument(
        "directory",
        nargs="?",
        metavar="DIRECTORY",
        help="the one ESP-IDF project in or under this directory; omit for "
             "the current directory",
    )

    # `flash` and `monitor` select one built application from a directory,
    # defaulting to the caller's working directory.
    for name in ("flash", "monitor"):
        subparsers.choices[name].add_argument(
            "directory",
            nargs="?",
            metavar="DIRECTORY",
            help="the one built ESP32 application at or under this directory "
                 "(searched recursively, then its enclosing project); omit "
                 "for the current directory",
        )

    # `test-linux` runs the host suites it discovers; `test-esp32` builds and
    # runs the on-target ones. Both take optional directories.
    test_linux_parser = subparsers.choices["test-linux"]
    _add_output_flags(test_linux_parser)
    test_linux_parser.add_argument(
        "directories",
        nargs="*",
        metavar="DIRECTORY",
        help="directories (every host (`linux`) test project in or under one "
             "is built and run); omit for the current directory",
    )
    test_esp32_parser = subparsers.choices["test-esp32"]
    _add_output_flags(test_esp32_parser)
    test_esp32_parser.add_argument(
        "directories",
        nargs="*",
        metavar="DIRECTORY",
        help="directories (every on-target ESP-IDF test project in or under "
             "one is built and run on the board); omit for the current "
             "directory",
    )

    # `clang-tidy` analyzes every project by default; naming directories or
    # files restricts the run (handy while working on one area). A directory
    # covers every C++ source below it; a file stands alone, and quoted globs
    # are expanded by dev.py. `--fix` forwards to clang-tidy, which then
    # rewrites the sources in place.
    tidy_parser = subparsers.choices["clang-tidy"]
    _add_output_flags(tidy_parser)
    tidy_parser.add_argument(
        "--fix",
        action="store_true",
        help="apply clang-tidy's suggested fixes in place; re-run "
             "`format` afterwards",
    )
    tidy_parser.add_argument(
        "directories",
        nargs="*",
        metavar="DIRECTORY|FILE",
        help="directories or C/C++ files (globs allowed); omit for the "
             "current directory",
    )

    # The format commands take optional directories or files, defaulting to
    # the current directory (see `_format_scopes`).
    for name in ("format", "format-check", "format-check-staged"):
        _add_output_flags(subparsers.choices[name])
        subparsers.choices[name].add_argument(
            "directories",
            nargs="*",
            metavar="DIRECTORY|FILE",
            help="directories or C/C++ files (globs allowed); omit for the "
                 "current directory",
        )

    _add_output_flags(subparsers.choices["pycodestyle"])
    _add_output_flags(subparsers.choices["self-check"])

    ci_skip_parser = subparsers.choices["ci-skip"]
    ci_skip_parser.add_argument(
        "--base",
        required=True,
        metavar="SHA",
        help="base commit of the change (the CI event's base or before sha)",
    )
    ci_skip_parser.add_argument(
        "--head",
        required=True,
        metavar="SHA",
        help="head commit of the change (the CI event's head or current sha)",
    )

    clean_parser = subparsers.choices["clean"]
    clean_parser.add_argument(
        "directories",
        nargs="*",
        metavar="DIRECTORY|FILE",
        help="directories or files to clean; omit to clean from the "
             "repository root",
    )

    shell_parser = subparsers.choices["shell"]
    shell_parser.add_argument(
        "-C",
        "--directory",
        metavar="DIR",
        default=None,
        help="change into DIR (a path in the container) before running the "
             "command; a relative DIR is resolved under /project",
    )
    shell_parser.add_argument(
        "args",
        nargs=argparse.REMAINDER,
        metavar="ARG",
        help="command (and arguments) to run in the container shell",
    )

    ssh_parser = subparsers.choices["ssh"]
    ssh_parser.add_argument(
        "args",
        nargs=argparse.REMAINDER,
        metavar="ARG",
        help="command (and arguments) to run over SSH; omit for an "
             "interactive login shell",
    )

    wifi_parser = subparsers.choices["wifi"]
    wifi_parser.add_argument(
        "args",
        nargs=argparse.REMAINDER,
        metavar="ARG",
        help="command (and arguments) to run in the opt-in WiFi container; "
             "omit for an interactive login shell",
    )

    clion_parser = subparsers.choices["clion-archive"]
    clion_parser.add_argument(
        "archive",
        nargs="?",
        default=None,
        metavar="ARCHIVE",
        help="CLion-*.tar.gz to copy; omit to use the only one in ~/Downloads",
    )

    vscode_parser = subparsers.choices["vscode-archive"]
    vscode_parser.add_argument(
        "--commit",
        default=None,
        metavar="SHA",
        help="40-hex commit to seed; omit to use the commit of the VS Code "
             "CLI on PATH",
    )
    vscode_parser.add_argument(
        "--quality",
        default=None,
        metavar="QUALITY",
        help="stable, insider, or exploration; omit to use the quality of the "
             "VS Code CLI on PATH",
    )
    vscode_parser.add_argument(
        "--force",
        action="store_true",
        help="replace a server that is already in the cache",
    )

    return parser


def _dispatch(args: argparse.Namespace) -> int:
    """Run the parsed command. Split out so `main` restores the mode."""
    if args.command == "shell":
        return cmd_shell(args.args, args.directory)
    if args.command == "ssh":
        return cmd_ssh(args.args)
    if args.command == "wifi":
        return cmd_wifi(args.args)
    if args.command == "clion-archive":
        return cmd_clion_archive(args.archive)
    if args.command == "vscode-archive":
        return cmd_vscode_archive(args.commit, args.quality, args.force)
    if args.command == "build":
        return cmd_build(args.directories, analyzer=args.analyzer)
    if args.command == "debug":
        return cmd_debug(args.directory, server=args.server,
                         build=args.build, flash=args.flash)
    if args.command in ("flash", "monitor"):
        return args.handler(args.directory)
    if args.command == "test-linux":
        return cmd_test_linux(args.directories)
    if args.command == "test-esp32":
        return cmd_test_esp32(args.directories)
    if args.command == "clang-tidy":
        scopes = _parse_tidy_scopes(args.directories)
        if scopes is None:
            return 1
        return cmd_clang_tidy(scopes, fix=args.fix)
    if args.command == "format":
        return cmd_format(args.directories)
    if args.command == "format-check":
        return cmd_format_check(args.directories)
    if args.command == "format-check-staged":
        return cmd_format_check_staged(args.directories)
    if args.command == "clean":
        return cmd_clean(args.directories)
    if args.command == "ci-skip":
        return cmd_ci_skip(args.base, args.head)
    if args.command == "git" and args.git_command == "ship":
        return cmd_git_ship(args.dry_run)
    if args.command == "update" and args.update_command == "spreadsheet":
        if args.spreadsheet_command == "login":
            return cmd_update_spreadsheet_login()
        return cmd_update_spreadsheet_actions(
            args.project_id, dry_run=args.dry_run
        )
    return args.handler()


def main(argv: list[str]) -> int:
    # `complete` takes a trailing prefix argument (e.g. `dev.py complete form`)
    # that argparse would reject, so handle it before building the parser.
    if len(argv) > 1 and argv[1] == "complete":
        return cmd_complete()

    # Convert the path relative to REPO_ROOT since the commands
    # are executed with cwd as REPO_ROOT.  Needed when we
    # re-execute dev.py inside the container.
    prog = Path(argv[0]).resolve()
    relative_prog = prog.relative_to(REPO_ROOT)
    sys.argv[0] = str(relative_prog)

    parser = _build_parser()
    args = parser.parse_args(_normalize_analyzer_argv(argv[1:]))
    # Restore the previous mode on the way out: the self-check calls `main`
    # in-process, and a mode left behind would decide the next command's
    # output. A real process ends here anyway.
    previous = _quiet()
    _set_quiet(_resolve_quiet(
        os.environ.get(OUTPUT_ENV),
        getattr(args, "quiet", False),
        getattr(args, "verbose", False),
        os.environ,
        sys.stdout.isatty(),
        sys.stderr.isatty(),
    ))
    try:
        return _dispatch(args)
    finally:
        _set_quiet(previous)


if __name__ == "__main__":
    sys.exit(main(sys.argv))

# CODE INSPECTION FINDING (scripts/dev.py:2790-2822)
# _opened_project_log_check() returns PROJECT_OPEN_PENDING on exec/read errors.
# wait_for_remote_project() only surfaces non-pending details, so a persistent
# read error polls silently until timeout. Consider surfacing pending error
# details or distinguishing "log not written yet" from "cannot read log".
# _remote_project_dir_log_check() hard-fails on read errors, which is clearer
# for its non-polling check.
#
# CODE INSPECTION FINDING (scripts/dev.py:2738-2822)
# _backend_download_log_check, _opened_project_log_check, and
# _remote_project_dir_log_check share compose-exec/cat/error-handling
# boilerplate. A small helper could reduce drift while keeping
# pending-vs-hard-fail behavior explicit.
