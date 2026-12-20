#!/usr/bin/env python3
"""Host-side unit tests for `scripts/dev.py`.

Run with:

    scripts/dev.py self-check

These exercise dev.py's own pure helpers (no ESP-IDF, no third-party
dependency): the `shell` command line it builds, and `shell`'s `-C DIR`
path resolution. A few probes run the pinned dev image in a throwaway
container, which is why this suite is host-only and needs Docker on the
host; without the daemon or the image they fail and name the pull command.
The standard-library `unittest` runner is used throughout, and `dev.py` is
imported in-process, so the tests run against the code being checked
rather than a copy.
"""

from __future__ import annotations

from contextlib import redirect_stderr, redirect_stdout
import io
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

# Make `import dev` work regardless of the caller's cwd: add this script's
# directory (scripts/) to sys.path, then import the module under test.
SCRIPTS_DIR = Path(__file__).resolve().parent
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import clion_manual_test  # noqa: E402
import dev  # noqa: E402  (import after sys.path is prepared)
import gcc_analyzer  # noqa: E402


class OutputModeTests(unittest.TestCase):
    """`_resolve_quiet` — the rule that picks captured or live output."""

    def resolve(self, **overrides):
        settings = {
            "forwarded": None,
            "force_quiet": False,
            "force_verbose": False,
            "env": {},
            "stdout_tty": True,
            "stderr_tty": True,
        }
        settings.update(overrides)
        return dev._resolve_quiet(**settings)

    def test_two_terminals_keep_live_output(self):
        self.assertFalse(self.resolve())

    def test_a_pipe_is_quiet(self):
        self.assertTrue(self.resolve(stdout_tty=False))

    def test_only_stderr_being_a_pipe_is_quiet(self):
        self.assertTrue(self.resolve(stderr_tty=False))

    def test_quiet_flag_wins_in_a_terminal(self):
        self.assertTrue(self.resolve(force_quiet=True))

    def test_verbose_flag_wins_without_a_terminal(self):
        self.assertFalse(
            self.resolve(force_verbose=True, stdout_tty=False,
                         stderr_tty=False)
        )

    def test_quiet_flag_beats_dev_verbose(self):
        self.assertTrue(
            self.resolve(force_quiet=True, env={"DEV_VERBOSE": "1"})
        )

    def test_verbose_flag_beats_dev_quiet(self):
        self.assertFalse(
            self.resolve(force_verbose=True, env={"DEV_QUIET": "1"})
        )

    def test_dev_quiet_beats_a_terminal(self):
        self.assertTrue(self.resolve(env={dev.QUIET_ENV: "1"}))

    def test_dev_verbose_beats_a_pipe(self):
        self.assertFalse(
            self.resolve(env={dev.VERBOSE_ENV: "1"}, stdout_tty=False)
        )

    def test_a_falsey_env_value_does_not_force_quiet(self):
        self.assertFalse(self.resolve(env={dev.QUIET_ENV: "0"}))

    def test_the_forwarded_decision_beats_flags(self):
        self.assertTrue(
            self.resolve(forwarded="quiet", force_verbose=True)
        )
        self.assertFalse(
            self.resolve(forwarded="live", force_quiet=True,
                         stdout_tty=False)
        )

    def test_the_forwarded_decision_beats_the_environment(self):
        self.assertFalse(
            self.resolve(forwarded="live", env={dev.QUIET_ENV: "1"})
        )

    def test_build_accepts_the_output_flags(self):
        parser = dev._build_parser()
        self.assertTrue(parser.parse_args(["build", "--quiet"]).quiet)
        self.assertTrue(parser.parse_args(["build", "--verbose"]).verbose)
        self.assertFalse(parser.parse_args(["build"]).quiet)
        self.assertFalse(parser.parse_args(["build"]).verbose)

    def test_no_quiet_is_an_alias_for_verbose(self):
        parser = dev._build_parser()
        self.assertTrue(parser.parse_args(["build", "--no-quiet"]).verbose)
        self.assertFalse(parser.parse_args(["build", "--no-quiet"]).quiet)

    def test_the_output_flags_are_exclusive(self):
        parser = dev._build_parser()
        with redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit):
                parser.parse_args(["build", "--quiet", "--verbose"])
        with redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit):
                parser.parse_args(["build", "--quiet", "--no-quiet"])


class DurationTests(unittest.TestCase):
    """`_format_duration` — the compact form in summaries and heartbeats."""

    def test_under_a_minute_is_seconds(self):
        self.assertEqual(dev._format_duration(0), "0s")
        self.assertEqual(dev._format_duration(34.4), "34s")

    def test_minutes_are_padded_seconds(self):
        self.assertEqual(dev._format_duration(90), "1:30")
        self.assertEqual(dev._format_duration(14 * 60 + 32), "14:32")

    def test_hours_add_a_field(self):
        self.assertEqual(dev._format_duration(3600), "1:00:00")
        self.assertEqual(dev._format_duration(3661), "1:01:01")


class HeartbeatTests(unittest.TestCase):
    """`_heartbeat_line` — what a long quiet command prints to stderr."""

    def test_names_the_task_elapsed_and_last_activity(self):
        self.assertEqual(
            dev._heartbeat_line("build", 90, "[142/307] Building CXX"),
            "build: 1:30 elapsed, last: [142/307] Building CXX",
        )

    def test_says_so_before_any_output(self):
        self.assertEqual(
            dev._heartbeat_line("build", 30, "   "),
            "build: 30s elapsed, last: (waiting for output)",
        )

    def test_truncates_a_long_activity_line(self):
        line = dev._heartbeat_line("build", 30, "x" * 200, width=20)
        self.assertEqual(line, "build: 30s elapsed, last: " + "x" * 17 + "...")


class FailureFilterTests(unittest.TestCase):
    """`_filter_ninja_failure` — only the unit that failed reaches the
    caller."""

    def test_drops_successful_compiles_before_the_failure(self):
        lines = [
            "[1/3] Building CXX object a.cpp.o",
            "[2/3] Building CXX object b.cpp.o",
            "FAILED: CMakeFiles/x.dir/b.cpp.o",
            "/usr/bin/c++ -c b.cpp",
            "b.cpp:9:3: error: no member named 'x'",
            "ninja: build stopped: subcommand failed.",
        ]
        self.assertEqual(
            dev._filter_ninja_failure(lines),
            [
                "FAILED: CMakeFiles/x.dir/b.cpp.o",
                "/usr/bin/c++ -c b.cpp",
                "b.cpp:9:3: error: no member named 'x'",
                "ninja: build stopped: subcommand failed.",
            ],
        )

    def test_knows_cmake_configure_errors(self):
        lines = ["-- Configuring done", "CMake Error at CMakeLists.txt:3", "x"]
        self.assertEqual(
            dev._filter_ninja_failure(lines),
            ["CMake Error at CMakeLists.txt:3", "x"],
        )

    def test_knows_a_missing_build_file(self):
        lines = ["ninja: error: unknown target 'all'"]
        self.assertEqual(dev._filter_ninja_failure(lines), lines)

    def test_an_unrecognised_stream_keeps_its_tail(self):
        lines = [f"line {number}" for number in range(100)]
        filtered = dev._filter_ninja_failure(lines)
        self.assertIn(f"last {dev.FAILURE_TAIL_LINES} line(s)", filtered[0])
        self.assertEqual(filtered[1:], lines[-dev.FAILURE_TAIL_LINES:])

    def test_an_empty_stream_filters_to_nothing(self):
        self.assertEqual(dev._filter_ninja_failure([]), [])


class TidyFailureFilterTests(unittest.TestCase):
    """`_filter_tidy_failure` — progress and counters out, findings in."""

    def test_keeps_only_findings(self):
        lines = [
            "Running clang-tidy for 104 files out of 104 in compilation "
            "database ...",
            "[  1/104][0.8s] clang-tidy --exclude-header-filter=^/project/ "
            "-p=/tmp/x -quiet --warnings-as-errors=* /project/a.cpp",
            "8540 warnings generated.",
            "/project/a.cpp:12:3: warning: narrowing conversion "
            "[bugprone-narrowing-conversions]",
            "/project/a.cpp:12:3: note: FIX-IT applied suggested code changes",
            "1 warning generated.",
        ]
        self.assertEqual(
            dev._filter_tidy_failure(lines),
            [
                "/project/a.cpp:12:3: warning: narrowing conversion "
                "[bugprone-narrowing-conversions]",
                "/project/a.cpp:12:3: note: FIX-IT applied suggested code "
                "changes",
            ],
        )

    def test_keeps_a_finding_without_a_location(self):
        self.assertEqual(
            dev._filter_tidy_failure(["error: too many errors emitted"]),
            ["error: too many errors emitted"],
        )

    def test_keeps_the_runner_own_error(self):
        line = "Error while processing /project/a.cpp."
        self.assertEqual(dev._filter_tidy_failure([line]), [line])

    def test_falls_back_to_the_tail_when_nothing_looks_like_a_finding(self):
        lines = [f"progress {number}" for number in range(60)]
        filtered = dev._filter_tidy_failure(lines)
        self.assertIn(f"last {dev.FAILURE_TAIL_LINES} line(s)", filtered[0])
        self.assertEqual(filtered[1:], lines[-dev.FAILURE_TAIL_LINES:])

    def test_an_empty_stream_filters_to_nothing(self):
        self.assertEqual(dev._filter_tidy_failure([]), [])


class UnittestFailureFilterTests(unittest.TestCase):
    """`_filter_unittest_failure` — failing tests only, tracebacks included."""

    def test_drops_progress_and_keeps_from_the_first_block(self):
        lines = [
            "test_a (m.C.test_a) ... ok",
            "test_b (m.C.test_b) ... FAIL",
            "",
            "==============================================================",
            "FAIL: test_b (m.C.test_b)",
            "--------------------------------------------------------------",
            "Traceback (most recent call last):",
            '  File "x.py", line 1, in test_b',
            "AssertionError: 1 != 2",
            "",
            "--------------------------------------------------------------",
            "Ran 2 tests in 0.1s",
            "",
            "FAILED (failures=1)",
        ]
        self.assertEqual(dev._filter_unittest_failure(lines), lines[4:])

    def test_keeps_error_blocks(self):
        lines = [
            "test_a (m.C.test_a) ... ERROR",
            "ERROR: test_a (m.C.test_a)",
            "Traceback (most recent call last):",
            "ModuleNotFoundError: no module named 'x'",
            "Ran 1 test in 0.1s",
            "FAILED (errors=1)",
        ]
        self.assertEqual(dev._filter_unittest_failure(lines), lines[1:])

    def test_a_crash_falls_back_to_the_tail(self):
        lines = [
            "test_a (m.C.test_a) ... ",
            "Segmentation fault (core dumped)",
        ]
        self.assertEqual(
            dev._filter_unittest_failure(lines),
            [f"(no failure marker; last {len(lines)} line(s))", *lines],
        )

    def test_an_empty_stream_filters_to_nothing(self):
        self.assertEqual(dev._filter_unittest_failure([]), [])


class UnittestCountTests(unittest.TestCase):
    """`_unittest_count` — the `N tests` detail of a self-check summary."""

    def test_parses_the_ran_line(self):
        self.assertEqual(
            dev._unittest_count(["Ran 493 tests in 14.3s"]), "493 tests"
        )

    def test_a_single_test_is_singular(self):
        self.assertEqual(
            dev._unittest_count(["Ran 1 test in 0.1s"]), "1 test"
        )

    def test_missing_count_falls_back_to_a_bare_noun(self):
        self.assertEqual(dev._unittest_count([]), "tests")


class PluralTests(unittest.TestCase):
    """`_plural` — the count detail in a summary line."""

    def test_singular_and_plural(self):
        self.assertEqual(dev._plural(1, "file"), "1 file")
        self.assertEqual(dev._plural(0, "file"), "0 files")
        self.assertEqual(dev._plural(2, "source"), "2 sources")


class UnityFailureFilterTests(unittest.TestCase):
    """`_filter_unity_failure` — passing tests out, failing ones in."""

    def test_keeps_failing_assertions_and_the_summary(self):
        lines = [
            "Running hal gpio: pins compare by value...",
            "./main/test_hal_gpio.cpp:49:hal gpio: pins compare by value:PASS",
            "./main/test_hal_gpio.cpp:59:hal gpio: conversion:FAIL: "
            "Expected 1 Was 2",
            "./main/test_hal_gpio.cpp:72:hal gpio: cheap value:PASS",
            "-----------------------",
            "3 Tests 1 Failures 0 Ignored",
            "FAIL",
        ]
        self.assertEqual(
            dev._filter_unity_failure(lines),
            [
                "./main/test_hal_gpio.cpp:59:hal gpio: conversion:FAIL: "
                "Expected 1 Was 2",
                "3 Tests 1 Failures 0 Ignored",
                "FAIL",
            ],
        )

    def test_a_crash_falls_back_to_the_tail(self):
        lines = [
            "Running hal gpio: pins compare by value...",
            "./main/test_hal_gpio.cpp:49:hal gpio: pins compare by value:PASS",
            "abort() was called at PC 0x400d1234",
            "Backtrace: 0x400d1234 0x400d5678",
        ]
        self.assertEqual(
            dev._filter_unity_failure(lines),
            [f"(no failure marker; last {len(lines)} line(s))", *lines],
        )

    def test_an_empty_stream_filters_to_nothing(self):
        self.assertEqual(dev._filter_unity_failure([]), [])


class QuietRunTaskTests(unittest.TestCase):
    """`run_task` — the success/failure contract, exercised end to end."""

    def setUp(self):
        dev._set_quiet(True)
        self.addCleanup(dev._set_quiet, False)

    def run_captured(self, source, failure_filter=dev._filter_ninja_failure):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            rc = dev.run_task(
                [sys.executable, "-c", source], "build",
                failure_filter=failure_filter,
            )
        return rc, out.getvalue(), err.getvalue()

    def test_success_prints_nothing(self):
        rc, out, err = self.run_captured("print('built')")
        self.assertEqual(rc, 0)
        self.assertEqual((out, err), ("", ""))

    def test_failure_prints_the_header_and_filtered_material(self):
        rc, out, err = self.run_captured(
            "print('[1/2] ok')\n"
            "print('FAILED: b.cpp.o')\n"
            "print('b.cpp:1:1: error: boom')\n"
            "raise SystemExit(2)"
        )
        self.assertEqual(rc, 2)
        self.assertEqual(out, "")
        self.assertEqual(
            err,
            "build: failed (exit 2)\n"
            "FAILED: b.cpp.o\n"
            "b.cpp:1:1: error: boom\n",
        )

    def test_a_findings_only_tool_keeps_its_whole_report(self):
        rc, _, err = self.run_captured(
            "print('a.cpp: analyzer failed (1)')\nraise SystemExit(1)",
            failure_filter=dev._filter_all,
        )
        self.assertEqual(rc, 1)
        self.assertEqual(
            err, "build: failed (exit 1)\na.cpp: analyzer failed (1)\n"
        )


class QuietSummaryTests(unittest.TestCase):
    """The commands print exactly one line when quiet and successful."""

    def setUp(self):
        dev._set_quiet(True)
        self.addCleanup(dev._set_quiet, False)

    def test_format(self):
        out = io.StringIO()
        with (
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(
                dev, "_escalated_scopes", side_effect=lambda scopes, *_: scopes
            ),
            mock.patch.object(dev, "source_files",
                              return_value=["a.cpp", "b.cpp"]),
            mock.patch.object(dev, "run_task", return_value=0),
            redirect_stdout(out),
        ):
            self.assertEqual(dev.cmd_format(["components"]), 0)
        self.assertRegex(out.getvalue(), r"^format: ok \(2 files, .+\)\n$")

    def test_format_check(self):
        out = io.StringIO()
        with (
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(
                dev, "_escalated_scopes", side_effect=lambda scopes, *_: scopes
            ),
            mock.patch.object(dev, "source_files", return_value=["a.cpp"]),
            mock.patch.object(dev, "run_task", return_value=0),
            redirect_stdout(out),
        ):
            self.assertEqual(dev.cmd_format_check(["components"]), 0)
        self.assertRegex(
            out.getvalue(), r"^format-check: ok \(1 file, .+\)\n$"
        )

    def test_pycodestyle(self):
        out = io.StringIO()
        with (
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(dev, "python_sources", return_value=["a.py"]),
            mock.patch.object(dev, "run_task", return_value=0),
            redirect_stdout(out),
        ):
            self.assertEqual(dev.cmd_pycodestyle(), 0)
        self.assertRegex(
            out.getvalue(), r"^pycodestyle: ok \(1 source, .+\)\n$"
        )

    def test_clang_tidy(self):
        units = [{"file": "/project/components/a.cpp"}]
        directories = [dev.REPO_ROOT / "components"]
        out = io.StringIO()
        with (
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(
                dev, "_escalated_scopes", return_value=directories
            ),
            mock.patch.object(dev, "_ensure_submodules", return_value=0),
            mock.patch.object(dev, "_project_at", return_value=None),
            mock.patch.object(
                dev, "_discover_tidy_databases", return_value=[]
            ),
            mock.patch.object(dev, "_tidy_units_under", return_value=units),
            mock.patch.object(dev, "_unique_tidy_units", return_value=units),
            mock.patch.object(dev, "_tidy_database"),
            mock.patch.object(dev, "_tidy_jobs", return_value=1),
            mock.patch.object(
                dev, "_tidy_run_command", return_value=["runner"]
            ),
            mock.patch.object(dev, "run_task", return_value=0),
            redirect_stdout(out),
        ):
            self.assertEqual(dev.cmd_clang_tidy(directories), 0)
        self.assertRegex(
            out.getvalue(), r"^clang-tidy: ok \(1 source, .+\)\n$"
        )

    def test_test_linux(self):
        suite = dev.REPO_ROOT / "components" / "utility"
        out = io.StringIO()
        with (
            mock.patch.object(dev, "_ensure_submodules", return_value=0),
            mock.patch.object(dev, "_needs_set_target", return_value=False),
            mock.patch.object(dev, "run_task", return_value=0),
            redirect_stdout(out),
        ):
            self.assertEqual(dev._run_suites([(suite, "x.elf")]), 0)
        self.assertRegex(
            out.getvalue(), r"^test-linux: ok \(1 suite, .+\)\n$"
        )

    def test_self_check(self):
        out = io.StringIO()
        with (
            mock.patch.object(dev, "is_in_container", return_value=False),
            mock.patch.object(
                dev, "_capture",
                return_value=(0, ["Ran 493 tests in 14.3s"]),
            ) as capture,
            redirect_stdout(out),
        ):
            self.assertEqual(dev.cmd_self_check(), 0)
        self.assertRegex(
            out.getvalue(), r"^self-check: ok \(493 tests, .+\)\n$"
        )
        # Quiet mode drops -v: the progress lines would only be filtered out.
        self.assertNotIn("-v", capture.call_args.args[0])


class ClaspCredentialsTests(unittest.TestCase):
    """The `clasp` token survives the ephemeral container it was created in."""

    def _compose(self) -> str:
        return (dev.REPO_ROOT / "docker" / "docker-compose.yml").read_text()

    def test_compose_mounts_the_host_file_at_the_image_home(self):
        self.assertIn(
            f"{dev.CLASP_CREDENTIALS}:/home/dev/.clasprc.json", self._compose()
        )

    def test_compose_mounts_it_read_write(self):
        # `clasp login` writes the token, so a `:ro` mount would break it.
        for line in self._compose().splitlines():
            if "/.clasprc.json" in line and line.strip().startswith("- "):
                self.assertNotIn(":ro", line)

    def test_creates_an_empty_token_file_with_the_callers_ownership(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = dev._ensure_clasp_credentials_file(Path(tmp))
            self.assertEqual(path, Path(tmp) / dev.CLASP_CREDENTIALS)
            self.assertEqual(path.read_text(), "{}\n")
            status = path.stat()
            self.assertEqual(
                (status.st_uid, status.st_gid), (os.getuid(), os.getgid())
            )
            self.assertEqual(status.st_mode & 0o777, 0o600)

    def test_an_existing_token_is_left_alone(self):
        with tempfile.TemporaryDirectory() as tmp:
            first = dev._ensure_clasp_credentials_file(Path(tmp))
            first.write_text('{"token": "kept"}')
            second = dev._ensure_clasp_credentials_file(Path(tmp))
            self.assertEqual(first, second)
            self.assertEqual(second.read_text(), '{"token": "kept"}')

    def test_compose_run_creates_it_before_starting_a_container(self):
        with mock.patch.object(dev, "_ensure_vscode_server_host_dir"), \
                mock.patch.object(
                    dev, "_ensure_clasp_credentials_file") as ensured, \
                mock.patch.object(dev, "run", return_value=0):
            dev.compose_run(["dev.py", "build"])
        ensured.assert_called_once_with()


class UpdateSpreadsheetCommandTests(unittest.TestCase):
    """`update spreadsheet` deploys without naming a project in the repo."""

    PROJECT = "1qcSRstS8Gvb1rCN65vjkEjw_ME8p7iOkIxvn1Wad_oun63oA0AnYI07t"
    DEPLOYMENT = (
        "AKfycbyH7vjP-_Ns_7zuIwvk0lvaihIUHBo__IhzDFVzn4KAD1hGsRv8iwk"
        "ClOjbynYsWJbAig"
    )

    def test_the_phrase_is_registered_and_discoverable(self):
        self.assertIn("update", dev.COMMANDS)
        self.assertEqual(
            dev.NESTED_COMPLETIONS[("update",)], ("spreadsheet",)
        )
        self.assertEqual(
            dev.NESTED_COMPLETIONS[("update", "spreadsheet")],
            ("actions", "login"),
        )

    def test_accepts_a_project_id(self):
        self.assertTrue(dev._spreadsheet_project_id_valid(self.PROJECT))
        self.assertTrue(dev._spreadsheet_project_id_valid("abc1234567"))

    def test_rejects_a_url_an_empty_string_and_a_short_token(self):
        for value in (
            "https://script.google.com/home/projects/x/edit",
            "",
            "short",
            "has space",
            "semi;colon",
        ):
            self.assertFalse(
                dev._spreadsheet_project_id_valid(value), value
            )

    def test_builds_the_exec_url_from_a_deployment_id(self):
        self.assertEqual(
            dev._spreadsheet_deployment_url(self.DEPLOYMENT),
            "https://script.google.com/macros/s/"
            f"{self.DEPLOYMENT}/exec",
        )

    def test_finds_the_published_deployment_and_skips_head(self):
        listing = (
            "Found 2 deployments.\n"
            "- AKfycbzHEADalias @HEAD \n"
            f"- {self.DEPLOYMENT} @6 - dev.py deploy\n"
        )
        self.assertEqual(
            dev._spreadsheet_deployment_id(listing), self.DEPLOYMENT
        )

    def test_reports_no_deployment_when_only_head_exists(self):
        listing = "Found 1 deployments.\n- AKfycbzHEADalias @HEAD \n"
        self.assertIsNone(dev._spreadsheet_deployment_id(listing))

    def test_the_binding_names_the_project_and_the_root(self):
        binding = json.loads(dev._spreadsheet_binding(self.PROJECT))
        self.assertEqual(binding, {"scriptId": self.PROJECT, "rootDir": "."})

    def test_connectivity_requires_the_json_body_not_the_status(self):
        def urlopen(_url, timeout=None):
            return _FakeResponse('{"ok":true}')

        with mock.patch.object(dev.urllib.request, "urlopen", urlopen):
            self.assertEqual(
                dev._spreadsheet_connectivity("https://example/exec"),
                (True, '{"ok":true}'),
            )

    def test_connectivity_accepts_the_latest_release_field(self):
        body = '{"ok":true,"latest":"v0.1-20261220"}'

        def urlopen(_url, timeout=None):
            return _FakeResponse(body)

        with mock.patch.object(dev.urllib.request, "urlopen", urlopen):
            self.assertEqual(
                dev._spreadsheet_connectivity("https://example/exec"),
                (True, body),
            )

    def test_connectivity_fails_on_the_html_error_page(self):
        def urlopen(_url, timeout=None):
            return _FakeResponse("<html>Error: bad</html>")

        with mock.patch.object(dev.urllib.request, "urlopen", urlopen):
            ok, body = dev._spreadsheet_connectivity("https://example/exec")
        self.assertFalse(ok)
        self.assertIn("Error", body)

    def test_connectivity_rejects_other_json_bodies(self):
        for body in ('{"ok":false}', '{"ok":true,"extra":1}',
                     '{"ok":true,"latest":5}'):
            def urlopen(_url, timeout=None, value=body):
                return _FakeResponse(value)

            with mock.patch.object(dev.urllib.request, "urlopen", urlopen):
                ok, _ = dev._spreadsheet_connectivity(
                    "https://example/exec")
            self.assertFalse(ok, body)

    def test_a_bad_project_id_never_starts_a_container(self):
        err = io.StringIO()
        with mock.patch.object(dev, "change_to_container") as hop, \
                redirect_stderr(err):
            self.assertEqual(dev.cmd_update_spreadsheet_actions("nope"), 1)
        hop.assert_not_called()
        self.assertIn("project ID", err.getvalue())

    def test_dry_run_writes_nothing(self):
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(dev, "SPREADSHEET_DIR", Path(tmp)), \
                mock.patch.object(dev, "change_to_container"), \
                redirect_stdout(io.StringIO()) as out:
            self.assertEqual(
                dev.cmd_update_spreadsheet_actions(
                    self.PROJECT, dry_run=True), 0)
            self.assertEqual(list(Path(tmp).iterdir()), [])
        self.assertIn("clasp update-deployment", out.getvalue())

    def test_an_existing_deployment_is_updated_not_recreated(self):
        calls = []

        def capture(cmd, label, cwd=None):
            calls.append((label, cmd))
            if label == "list-deployments":
                return 0, [f"- {self.DEPLOYMENT} @6 - dev.py deploy"]
            return 0, [f"Redeployed {self.DEPLOYMENT} @7"]

        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(dev, "SPREADSHEET_DIR", Path(tmp)), \
                mock.patch.object(dev, "change_to_container"), \
                mock.patch.object(dev, "run", return_value=0), \
                mock.patch.object(dev, "_capture", side_effect=capture), \
                mock.patch.object(
                    dev, "_spreadsheet_connectivity",
                    return_value=(True, '{"ok":true}')), \
                redirect_stdout(io.StringIO()) as out:
            self.assertEqual(
                dev.cmd_update_spreadsheet_actions(self.PROJECT), 0)
        labels = [label for label, _ in calls]
        self.assertIn("update-deployment", labels)
        self.assertNotIn("create-deployment", labels)
        self.assertIn("Connectivity: ok", out.getvalue())
        self.assertIn("GET  https://script.google.com", out.getvalue())


class SpreadsheetTestCommandTests(unittest.TestCase):
    """`test-spreadsheet` reports like every other test command."""

    def test_counts_the_passes_node_reports(self):
        self.assertEqual(
            dev._node_test_summary(["# tests 25", "# pass 25"]), "25 cases"
        )
        self.assertEqual(dev._node_test_summary(["# pass 1"]), "1 case")

    def test_falls_back_when_the_output_is_unexpected(self):
        self.assertEqual(dev._node_test_summary([]), "the suite")
        self.assertEqual(dev._node_test_summary(["# fail 1"]), "the suite")


class _FakeResponse:
    """Minimal stand-in for the object `urlopen` returns."""

    def __init__(self, body: str):
        self._body = body.encode("utf-8")

    def read(self) -> bytes:
        return self._body

    def __enter__(self):
        return self

    def __exit__(self, *_):
        return False


class QcCommandTests(unittest.TestCase):
    """`qc` runs the local quality gate over the whole tree, in order."""

    def test_qc_hops_once_then_runs_every_step_in_order(self):
        calls = []

        def recorder(name, result=0):
            def step(*_):
                calls.append(name)
                return result
            return step

        with (
            mock.patch.object(dev, "change_to_container") as hop,
            mock.patch.object(
                dev, "cmd_format", side_effect=recorder("format")
            ),
            mock.patch.object(
                dev, "cmd_build", side_effect=recorder("build")
            ),
            mock.patch.object(
                dev, "cmd_test_linux", side_effect=recorder("test-linux")
            ),
            mock.patch.object(
                dev, "cmd_test_spreadsheet",
                side_effect=recorder("test-spreadsheet"),
            ),
            mock.patch.object(
                dev, "cmd_clang_tidy", side_effect=recorder("clang-tidy")
            ),
        ):
            self.assertEqual(dev.cmd_qc(), 0)
        self.assertEqual(
            calls,
            ["format", "build", "test-linux", "test-spreadsheet",
             "clang-tidy"],
        )
        hop.assert_called_once_with(["qc"])

    def test_qc_passes_the_repository_root_to_every_step(self):
        with (
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(dev, "cmd_format", return_value=0) as fmt,
            mock.patch.object(dev, "cmd_build", return_value=0) as build,
            mock.patch.object(
                dev, "cmd_test_linux", return_value=0
            ) as test,
            mock.patch.object(dev, "cmd_test_spreadsheet", return_value=0),
            mock.patch.object(dev, "cmd_clang_tidy", return_value=0) as tidy,
        ):
            self.assertEqual(dev.cmd_qc(), 0)
        fmt.assert_called_once_with([str(dev.REPO_ROOT)])
        build.assert_called_once_with([str(dev.REPO_ROOT)])
        test.assert_called_once_with([str(dev.REPO_ROOT)])
        tidy.assert_called_once_with([dev.REPO_ROOT])

    def test_qc_stops_at_the_first_failure(self):
        calls = []

        def recorder(name, result=0):
            def step(*_):
                calls.append(name)
                return result
            return step

        err = io.StringIO()
        with (
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(
                dev, "cmd_format", side_effect=recorder("format")
            ),
            mock.patch.object(
                dev, "cmd_build", side_effect=recorder("build", 3)
            ),
            mock.patch.object(dev, "cmd_test_linux") as test,
            mock.patch.object(dev, "cmd_test_spreadsheet") as spreadsheet,
            mock.patch.object(dev, "cmd_clang_tidy") as tidy,
            redirect_stderr(err),
        ):
            self.assertEqual(dev.cmd_qc(), 3)
        self.assertEqual(calls, ["format", "build"])
        test.assert_not_called()
        spreadsheet.assert_not_called()
        tidy.assert_not_called()
        self.assertIn("qc: failed at build", err.getvalue())


class ClionBuildCommandTests(unittest.TestCase):
    """`clion-build` builds, then refreshes both CLion artifacts."""

    def test_hops_once_then_builds_and_regenerates_in_order(self):
        calls = []

        def recorder(name, result=0):
            def step(*_):
                calls.append(name)
                return result
            return step

        with (
            mock.patch.object(dev, "change_to_container") as hop,
            mock.patch.object(
                dev, "cmd_build", side_effect=recorder("build")
            ),
            mock.patch.object(
                dev, "cmd_clion_compdb", side_effect=recorder("compdb")
            ),
            mock.patch.object(
                dev, "cmd_clion_run_configs",
                side_effect=recorder("run-configs"),
            ),
        ):
            self.assertEqual(dev.cmd_clion_build(), 0)
        self.assertEqual(calls, ["build", "compdb", "run-configs"])
        hop.assert_called_once_with(["clion-build"])

    def test_builds_only_the_repository_root(self):
        with (
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(dev, "cmd_build", return_value=0) as build,
            mock.patch.object(dev, "cmd_clion_compdb", return_value=0),
            mock.patch.object(dev, "cmd_clion_run_configs", return_value=0),
        ):
            self.assertEqual(dev.cmd_clion_build(), 0)
        build.assert_called_once_with([str(dev.REPO_ROOT)])

    def test_stops_at_the_first_failure(self):
        calls = []

        def recorder(name, result=0):
            def step(*_):
                calls.append(name)
                return result
            return step

        err = io.StringIO()
        with (
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(
                dev, "cmd_build", side_effect=recorder("build")
            ),
            mock.patch.object(
                dev, "cmd_clion_compdb",
                side_effect=recorder("compdb", 1),
            ),
            mock.patch.object(dev, "cmd_clion_run_configs") as configs,
            redirect_stderr(err),
        ):
            self.assertEqual(dev.cmd_clion_build(), 1)
        self.assertEqual(calls, ["build", "compdb"])
        configs.assert_not_called()
        self.assertIn("clion-build: failed at clion-compdb", err.getvalue())


class StaleBranchSelectionTests(unittest.TestCase):
    """Pure selection of branches safe to delete."""

    def test_keeps_only_merged_branches_on_each_side(self):
        local_only = "1" * 40
        both = "2" * 40
        unmerged = "3" * 40
        remote_only = "4" * 40
        stale, mismatches = dev._stale_branches(
            {"local-only": local_only, "both": both, "unmerged": unmerged},
            {"remote-only": remote_only, "both": both, "unmerged": unmerged},
            lambda sha: sha in {local_only, both, remote_only},
        )
        self.assertEqual(
            [(branch.name, branch.local, branch.remote) for branch in stale],
            [
                ("both", True, True),
                ("local-only", True, False),
                ("remote-only", False, True),
            ],
        )
        self.assertEqual(mismatches, [])

    def test_different_tips_are_skipped_before_the_merge_test(self):
        local_tip = "a" * 40
        remote_tip = "b" * 40
        stale, mismatches = dev._stale_branches(
            {"topic": local_tip},
            {"topic": remote_tip},
            lambda _: True,
        )
        self.assertEqual(stale, [])
        self.assertEqual(len(mismatches), 1)
        self.assertIn("topic", mismatches[0])
        self.assertIn(local_tip[:12], mismatches[0])
        self.assertIn(remote_tip[:12], mismatches[0])

    def test_protected_and_current_branches_are_never_selected(self):
        tip = "c" * 40
        stale, _ = dev._stale_branches(
            {"v0.1": tip, "current": tip, "topic": tip},
            {"v0.1": tip},
            lambda _: True,
            protected=("v0.1",),
            current="current",
        )
        self.assertEqual(
            [(branch.name, branch.local, branch.remote) for branch in stale],
            [("topic", True, False)],
        )

    def test_unmerged_branches_are_not_selected(self):
        stale, _ = dev._stale_branches(
            {"topic": "d" * 40}, {}, lambda _: False
        )
        self.assertEqual(stale, [])

    def test_drift_lines_describe_ahead_behind_and_diverged(self):
        self.assertEqual(dev._drift_lines(0, 0), [])
        self.assertIn("ahead of", dev._drift_lines(2, 0)[0])
        self.assertIn("behind", dev._drift_lines(0, 3)[0])
        diverged = dev._drift_lines(1, 2)[0]
        self.assertIn("ahead and", diverged)
        self.assertIn("behind", diverged)


class StaleBranchCommandTests(unittest.TestCase):
    """`git remove stale branches` guards, lists, confirms, and deletes."""

    def _run(self, *, local, remote, merged=True, answer=True,
             fetch=True, tips=None):
        self.deleted_local = []
        self.deleted_remote = []
        self.prompts = []

        def delete_local(name):
            self.deleted_local.append(name)
            return True

        def delete_remote(name):
            self.deleted_remote.append(name)
            return True

        with (
            mock.patch.object(dev, "_fetch_origin", return_value=fetch),
            mock.patch.object(
                dev, "_version_branch_tips",
                return_value=tips or ("a" * 40, "a" * 40),
            ),
            mock.patch.object(dev, "_version_drift",
                              return_value=["local v0.1 is 1 commit(s) "
                                            "behind origin/v0.1"]),
            mock.patch.object(dev, "_branch_tips",
                              side_effect=[local, remote]),
            mock.patch.object(dev, "_current_branch", return_value=None),
            mock.patch.object(dev, "_is_merged", return_value=merged),
            mock.patch.object(
                dev, "prompt_yes_no",
                side_effect=lambda prompt: self.prompts.append(prompt)
                or answer,
            ),
            mock.patch.object(
                dev, "_delete_local_branch", side_effect=delete_local
            ),
            mock.patch.object(
                dev, "_delete_remote_branch", side_effect=delete_remote
            ),
            redirect_stdout(io.StringIO()) as out,
            redirect_stderr(io.StringIO()) as err,
        ):
            rc = dev.cmd_git_remove_stale_branches()
        return rc, out.getvalue(), err.getvalue()

    def test_deletes_both_sides_after_confirmation(self):
        rc, _, _ = self._run(
            local={"topic": "b" * 40},
            remote={"topic": "b" * 40},
        )
        self.assertEqual(rc, 0)
        self.assertEqual(self.deleted_local, ["topic"])
        self.assertEqual(self.deleted_remote, ["topic"])
        self.assertEqual(len(self.prompts), 1)

    def test_local_and_remote_only_branches_delete_the_existing_side(self):
        rc, _, _ = self._run(
            local={"local-only": "b" * 40},
            remote={"remote-only": "c" * 40},
        )
        self.assertEqual(rc, 0)
        self.assertEqual(self.deleted_local, ["local-only"])
        self.assertEqual(self.deleted_remote, ["remote-only"])

    def test_no_answer_aborts_without_deleting(self):
        rc, _, err = self._run(
            local={"topic": "b" * 40},
            remote={"topic": "b" * 40},
            answer=False,
        )
        self.assertEqual(rc, 1)
        self.assertEqual(self.deleted_local, [])
        self.assertEqual(self.deleted_remote, [])
        self.assertIn("aborted", err)

    def test_fetch_failure_stops_before_reading_branches(self):
        rc, _, _ = self._run(local={}, remote={}, fetch=False)
        self.assertEqual(rc, 1)
        self.assertEqual(self.prompts, [])

    def test_fetch_failure_reports_the_git_error(self):
        result = mock.Mock(returncode=1, stderr="network down\n", stdout="")
        err = io.StringIO()
        with (
            mock.patch.object(dev, "_git_result", return_value=result),
            redirect_stderr(err),
        ):
            self.assertFalse(dev._fetch_origin())
        self.assertIn("fetch", err.getvalue())
        self.assertIn("network down", err.getvalue())

    def test_mismatched_version_branches_stop_with_an_explanation(self):
        rc, _, err = self._run(
            local={"topic": "b" * 40},
            remote={"topic": "b" * 40},
            tips=("a" * 40, "d" * 40),
        )
        self.assertEqual(rc, 1)
        self.assertEqual(self.deleted_local, [])
        self.assertIn("not up to date", err)
        self.assertIn("1 commit(s) behind", err)

    def test_no_stale_branches_does_not_prompt(self):
        rc, _, _ = self._run(local={}, remote={})
        self.assertEqual(rc, 0)
        self.assertEqual(self.prompts, [])

    def test_tip_mismatches_are_reported_and_not_deleted(self):
        rc, out, _ = self._run(
            local={"topic": "b" * 40},
            remote={"topic": "c" * 40},
        )
        self.assertEqual(rc, 0)
        self.assertEqual(self.deleted_local, [])
        self.assertEqual(self.deleted_remote, [])
        self.assertIn("skipping", out)

    def test_deletion_failure_returns_non_zero(self):
        with (
            mock.patch.object(dev, "_fetch_origin", return_value=True),
            mock.patch.object(
                dev, "_version_branch_tips",
                return_value=("a" * 40, "a" * 40),
            ),
            mock.patch.object(
                dev, "_branch_tips",
                side_effect=[
                    {"topic": "b" * 40},
                    {"topic": "b" * 40},
                ],
            ),
            mock.patch.object(dev, "_current_branch", return_value=None),
            mock.patch.object(dev, "_is_merged", return_value=True),
            mock.patch.object(dev, "prompt_yes_no", return_value=True),
            mock.patch.object(dev, "_delete_local_branch",
                              return_value=True),
            mock.patch.object(dev, "_delete_remote_branch",
                              return_value=False),
            redirect_stdout(io.StringIO()),
            redirect_stderr(io.StringIO()) as err,
        ):
            self.assertEqual(dev.cmd_git_remove_stale_branches(), 1)
        self.assertIn("deletion(s) failed", err.getvalue())


class ShipHelperTests(unittest.TestCase):
    """Pure helpers behind `git ship`."""

    def test_protected_branches_follow_the_version_pattern(self):
        for name in ("v0.1", "v1.2", "v10.20.30"):
            with self.subTest(name=name):
                self.assertTrue(dev._is_protected_branch(name))
        for name in ("devpy/v0.1", "v0", "v0.1.2.3", "main"):
            with self.subTest(name=name):
                self.assertFalse(dev._is_protected_branch(name))

    def test_branch_names_slug_the_subject(self):
        self.assertEqual(
            dev._ship_branch_name("Add Git Ship Command!"),
            "devpy/add-git-ship-command",
        )
        self.assertEqual(dev._ship_branch_name("!!!"), "devpy/change")
        self.assertEqual(
            dev._ship_branch_name("a" * 80),
            "devpy/" + "a" * 48,
        )

    def test_title_validation_accepts_seventy_two_columns(self):
        self.assertIsNone(dev._ship_title_error("a" * 72))
        self.assertIn("73", dev._ship_title_error("a" * 73))

    def test_title_validation_rejects_empty_multiline_and_periods(self):
        self.assertIn("empty", dev._ship_title_error("  "))
        self.assertIn("one line", dev._ship_title_error("one\ntwo"))
        self.assertIn("period", dev._ship_title_error("A title."))

    def test_commit_subject_is_the_first_non_blank_line(self):
        self.assertEqual(
            dev._ship_commit_subject("\nSubject line\n\nBody\n"),
            "Subject line",
        )
        self.assertEqual(dev._ship_commit_subject("\n\n"), "")

    def test_commit_records_keep_multiline_bodies(self):
        text = (
            "a" * 40 + "\x1fFirst\x1fbody one\nbody two\x1e"
            + "b" * 40 + "\x1fSecond\x1f\x1e"
        )
        self.assertEqual(
            dev._parse_commit_records(text),
            [
                dev.ShipCommit("a" * 40, "First", "body one\nbody two"),
                dev.ShipCommit("b" * 40, "Second", ""),
            ],
        )

    def test_malformed_commit_records_raise(self):
        with self.assertRaises(ValueError):
            dev._parse_commit_records("no separators\x1e")

    def test_briefing_names_the_commit_range_and_files(self):
        lines = dev._ship_briefing_lines(
            "devpy/topic",
            "c" * 40,
            [dev.ShipCommit("d" * 40, "Subject", "Body line")],
            {"number": 7, "isDraft": True, "url": "https://example/7"},
            [(".git/commit_msg.txt", True), (".git/pr_title.txt", False)],
        )
        text = "\n".join(lines)
        self.assertIn("devpy/topic -> v0.1", text)
        self.assertIn("branch point cccccccccccc", text)
        self.assertIn("PR #7 (draft)", text)
        self.assertIn("=== dddddddddddd Subject", text)
        self.assertIn("Body line", text)
        self.assertIn(".git/commit_msg.txt (found)", text)
        self.assertIn(".git/pr_title.txt (missing)", text)

    def test_briefing_explains_a_protected_branch(self):
        lines = dev._ship_briefing_lines(
            "v0.1", "c" * 40, [], None, []
        )
        self.assertIn("a new devpy/<subject-slug> branch", lines[0])
        self.assertIn("no open pull request", "\n".join(lines))

    def test_file_states_check_the_repository_root(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / ".git").mkdir()
            (root / ".git" / "commit_msg.txt").write_text("Subject\n")
            states = dict(dev._ship_file_states(root))
        self.assertTrue(states[".git/commit_msg.txt"])
        self.assertFalse(states[".git/pr_title.txt"])

    def test_host_token_prefers_the_environment(self):
        with (
            mock.patch.dict(
                os.environ, {"GH_TOKEN": " env-token "}, clear=False
            ),
            mock.patch.object(dev.subprocess, "run") as run,
        ):
            self.assertEqual(dev._host_github_token(), "env-token")
        run.assert_not_called()

    def test_host_token_falls_back_to_gh_auth_token(self):
        completed = subprocess.CompletedProcess(
            [], 0, stdout="gh-token\n", stderr=""
        )
        with (
            mock.patch.dict(os.environ, {}, clear=True),
            mock.patch.object(
                dev.subprocess, "run", return_value=completed
            ) as run,
        ):
            self.assertEqual(dev._host_github_token(), "gh-token")
        self.assertEqual(run.call_args.args[0], ("gh", "auth", "token"))

    def test_host_token_failure_is_reported(self):
        completed = subprocess.CompletedProcess(
            [], 1, stdout="", stderr="not logged in\n"
        )
        with (
            mock.patch.dict(os.environ, {}, clear=True),
            mock.patch.object(dev.subprocess, "run", return_value=completed),
            redirect_stderr(io.StringIO()) as err,
        ):
            self.assertIsNone(dev._host_github_token())
        self.assertIn("GH_TOKEN", err.getvalue())


class ShipCommandTests(unittest.TestCase):
    """`git ship` wiring and the read-only path."""

    def test_parser_accepts_dry_run(self):
        args = dev._build_parser().parse_args(["git", "ship", "--dry-run"])
        self.assertIs(args.handler, dev.cmd_git_ship)
        self.assertTrue(args.dry_run)
        args = dev._build_parser().parse_args(["git", "ship"])
        self.assertFalse(args.dry_run)

    def test_completion_offers_ship(self):
        old = sys.argv
        try:
            sys.argv = ["dev.py", "complete", "git", "sh"]
            buf = io.StringIO()
            with redirect_stdout(buf):
                dev.cmd_complete()
        finally:
            sys.argv = old
        self.assertEqual(buf.getvalue().split(), ["ship"])

    def test_host_half_sets_the_token_and_reexecutes(self):
        with (
            mock.patch.object(dev, "is_in_container", return_value=False),
            mock.patch.object(
                dev, "_host_github_token", return_value="token"
            ),
            mock.patch.object(
                dev, "change_to_container", side_effect=SystemExit(0)
            ) as hop,
            mock.patch.dict(os.environ, {"GH_TOKEN": ""}, clear=False),
        ):
            with self.assertRaises(SystemExit):
                dev.cmd_git_ship(dry_run=True)
            self.assertEqual(os.environ["GH_TOKEN"], "token")
        hop.assert_called_once_with(["git", "ship", "--dry-run"])

    def test_container_half_prints_the_briefing(self):
        with (
            mock.patch.object(dev, "is_in_container", return_value=True),
            mock.patch.object(dev, "_current_branch", return_value="topic"),
            mock.patch.object(dev, "_ship_merge_base", return_value="c" * 40),
            mock.patch.object(dev, "_ship_commits", return_value=[]),
            mock.patch.object(dev, "_ship_open_pr", return_value=(True, None)),
            mock.patch.object(dev, "_ship_file_states", return_value=[]),
            redirect_stdout(io.StringIO()) as out,
        ):
            rc = dev.cmd_git_ship(dry_run=True)
        self.assertEqual(rc, 0)
        self.assertIn("topic -> v0.1", out.getvalue())

    def test_container_half_fails_closed_on_gh_errors(self):
        with (
            mock.patch.object(dev, "is_in_container", return_value=True),
            mock.patch.object(dev, "_current_branch", return_value="topic"),
            mock.patch.object(dev, "_ship_merge_base", return_value="c" * 40),
            mock.patch.object(dev, "_ship_commits", return_value=[]),
            mock.patch.object(
                dev, "_ship_open_pr", return_value=(False, None)
            ),
            redirect_stdout(io.StringIO()),
            redirect_stderr(io.StringIO()),
        ):
            self.assertEqual(dev.cmd_git_ship(dry_run=True), 1)


class ShipHandoverTests(unittest.TestCase):
    """`git ship` reads and validates all three handover files."""

    def _root(self, directory):
        root = Path(directory)
        (root / ".git").mkdir()
        return root

    def _write(self, root, path, text):
        (root / path).write_text(text, encoding="utf-8")

    def test_valid_texts_are_returned_with_a_stripped_title(self):
        with tempfile.TemporaryDirectory() as directory:
            root = self._root(directory)
            self._write(root, dev.SHIP_COMMIT_FILE, "Subject\n\nBody\n")
            self._write(root, dev.SHIP_PR_TITLE_FILE, "  A title  \n")
            self._write(root, dev.SHIP_PR_BODY_FILE, "Description\n")
            self.assertEqual(
                dev._ship_texts(root),
                ("Subject\n\nBody\n", "A title", "Description\n"),
            )

    def test_a_missing_file_stops_before_returning_text(self):
        with tempfile.TemporaryDirectory() as directory:
            root = self._root(directory)
            self._write(root, dev.SHIP_COMMIT_FILE, "Subject\n")
            self._write(root, dev.SHIP_PR_TITLE_FILE, "Title\n")
            with redirect_stderr(io.StringIO()) as err:
                self.assertIsNone(dev._ship_texts(root))
        self.assertIn("pr_body.md", err.getvalue())

    def test_a_long_commit_subject_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = self._root(directory)
            self._write(root, dev.SHIP_COMMIT_FILE, "a" * 73 + "\n")
            self._write(root, dev.SHIP_PR_TITLE_FILE, "Title\n")
            self._write(root, dev.SHIP_PR_BODY_FILE, "Body\n")
            with redirect_stderr(io.StringIO()) as err:
                self.assertIsNone(dev._ship_texts(root))
        self.assertIn("commit subject", err.getvalue())

    def test_a_trailing_period_in_the_pr_title_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = self._root(directory)
            self._write(root, dev.SHIP_COMMIT_FILE, "Subject\n")
            self._write(root, dev.SHIP_PR_TITLE_FILE, "Title.\n")
            self._write(root, dev.SHIP_PR_BODY_FILE, "Body\n")
            with redirect_stderr(io.StringIO()) as err:
                self.assertIsNone(dev._ship_texts(root))
        self.assertIn("period", err.getvalue())


class ShipCommitPushTests(unittest.TestCase):
    """`git ship` stages, commits, and pushes without a PR yet."""

    def _result(self, returncode, stdout="", stderr=""):
        return subprocess.CompletedProcess(
            [], returncode, stdout=stdout, stderr=stderr
        )

    def test_a_clean_index_skips_the_commit(self):
        with mock.patch.object(
            dev, "_git_result", return_value=self._result(0)
        ) as git:
            self.assertEqual(dev._ship_commit_if_needed(), (True, False))
        git.assert_called_once_with("diff", "--cached", "--quiet")

    def test_staged_changes_are_committed(self):
        with mock.patch.object(
            dev,
            "_git_result",
            side_effect=[self._result(1), self._result(0)],
        ) as git:
            self.assertEqual(dev._ship_commit_if_needed(), (True, True))
        self.assertEqual(
            git.call_args.args,
            ("commit", "-F", ".git/commit_msg.txt"),
        )

    def test_a_failed_diff_is_reported(self):
        with (
            mock.patch.object(
                dev,
                "_git_result",
                return_value=self._result(2, stderr="bad index\n"),
            ),
            redirect_stderr(io.StringIO()) as err,
        ):
            self.assertEqual(
                dev._ship_commit_if_needed(), (False, False)
            )
        self.assertIn("bad index", err.getvalue())

    def test_a_feature_branch_is_used_as_is(self):
        with (
            mock.patch.object(dev, "_current_branch", return_value="topic"),
            mock.patch.object(dev, "_git_result") as git,
        ):
            self.assertEqual(dev._ship_work_branch("Subject"), "topic")
        git.assert_not_called()

    def test_a_protected_branch_creates_the_devpy_branch(self):
        with (
            mock.patch.object(dev, "_current_branch", return_value="v0.1"),
            mock.patch.object(
                dev, "_git_result", return_value=self._result(0)
            ) as git,
        ):
            self.assertEqual(
                dev._ship_work_branch("Add Git Ship"),
                "devpy/add-git-ship",
            )
        git.assert_called_once_with(
            "switch", "-c", "devpy/add-git-ship"
        )

    def test_a_detached_head_stops_before_staging(self):
        with (
            mock.patch.object(dev, "_current_branch", return_value=None),
            redirect_stderr(io.StringIO()) as err,
        ):
            self.assertIsNone(dev._ship_work_branch("Subject"))
        self.assertIn("detached", err.getvalue())

    def test_push_sets_the_upstream(self):
        with mock.patch.object(
            dev, "_git_result", return_value=self._result(0)
        ) as git:
            self.assertTrue(dev._ship_push("topic"))
        git.assert_called_once_with("push", "-u", "origin", "topic")

    def test_push_failure_prints_the_hook_output(self):
        with (
            mock.patch.object(
                dev,
                "_git_result",
                return_value=self._result(1, stderr="push blocked\n"),
            ),
            redirect_stderr(io.StringIO()) as err,
        ):
            self.assertFalse(dev._ship_push("topic"))
        self.assertIn("push blocked", err.getvalue())

    def test_fetch_failure_stops_before_the_branch_point(self):
        with (
            mock.patch.object(
                dev,
                "_git_result",
                return_value=self._result(1, stderr="network down\n"),
            ),
            redirect_stderr(io.StringIO()) as err,
        ):
            self.assertFalse(dev._ship_fetch_base())
        self.assertIn("network down", err.getvalue())

    def test_invalid_texts_stop_before_fetching(self):
        with (
            mock.patch.object(dev, "_ship_texts", return_value=None),
            mock.patch.object(dev, "_ship_fetch_base") as fetch,
            redirect_stderr(io.StringIO()),
        ):
            self.assertIsNone(dev._ship_commit_and_push())
        fetch.assert_not_called()

    def test_real_ship_commits_and_pushes(self):
        with (
            mock.patch.object(
                dev,
                "_ship_texts",
                return_value=("Subject\n", "Title", "Body"),
            ),
            mock.patch.object(dev, "_ship_fetch_base", return_value=True),
            mock.patch.object(
                dev, "_ship_work_branch", return_value="topic"
            ) as branch,
            mock.patch.object(dev, "_ship_stage", return_value=True) as stage,
            mock.patch.object(
                dev, "_ship_commit_if_needed", return_value=(True, True)
            ),
            mock.patch.object(dev, "_ship_push", return_value=True) as push,
            mock.patch.object(dev, "_ship_head_sha", return_value="abc1234"),
        ):
            pushed = dev._ship_commit_and_push()
        self.assertEqual(
            pushed, dev.ShipPush("topic", "abc1234", "Title", "Body")
        )
        branch.assert_called_once_with("Subject")
        stage.assert_called_once_with()
        push.assert_called_once_with("topic")


class ShipPullRequestTests(unittest.TestCase):
    """`git ship` publishes and refreshes the pull request."""

    def _result(self, returncode, stdout="", stderr=""):
        return subprocess.CompletedProcess(
            [], returncode, stdout=stdout, stderr=stderr
        )

    def test_a_new_body_gets_the_pull_request_trailer(self):
        self.assertEqual(
            dev._ship_body_with_link("Body\n", "https://x/pull/12"),
            "Body\n\npull_request: https://x/pull/12\n",
        )

    def test_an_existing_trailer_is_replaced(self):
        self.assertEqual(
            dev._ship_body_with_link(
                "Body\n\npull_request: https://x/pull/1\n",
                "https://x/pull/12",
            ),
            "Body\n\npull_request: https://x/pull/12\n",
        )

    def test_an_empty_body_is_only_the_trailer(self):
        self.assertEqual(
            dev._ship_body_with_link("", "https://x/pull/12"),
            "pull_request: https://x/pull/12\n",
        )

    def test_the_pr_number_is_read_from_the_url(self):
        self.assertEqual(
            dev._pr_number_from_url("https://github.com/o/r/pull/12"),
            12,
        )
        self.assertIsNone(dev._pr_number_from_url("not a url"))

    def test_correct_merge_settings_need_no_patch(self):
        settings = json.dumps({
            "merge_commit_title": "PR_TITLE",
            "merge_commit_message": "PR_BODY",
        })
        with mock.patch.object(
            dev, "_gh_result", return_value=self._result(0, settings)
        ) as gh:
            self.assertTrue(dev._ship_merge_settings())
        gh.assert_called_once_with("api", "repos/{owner}/{repo}")

    def test_wrong_merge_settings_are_repaired(self):
        settings = json.dumps({
            "merge_commit_title": "MERGE_MESSAGE",
            "merge_commit_message": "PR_TITLE",
        })
        with mock.patch.object(
            dev,
            "_gh_result",
            side_effect=[self._result(0, settings), self._result(0)],
        ) as gh:
            self.assertTrue(dev._ship_merge_settings())
        patch_args = gh.call_args.args
        self.assertIn("-X", patch_args)
        self.assertIn("PATCH", patch_args)
        self.assertIn("merge_commit_title=PR_TITLE", patch_args)
        self.assertIn("merge_commit_message=PR_BODY", patch_args)

    def test_unreadable_merge_settings_fail_closed(self):
        with (
            mock.patch.object(
                dev,
                "_gh_result",
                return_value=self._result(1, stderr="no auth\n"),
            ),
            redirect_stderr(io.StringIO()) as err,
        ):
            self.assertFalse(dev._ship_merge_settings())
        self.assertIn("no auth", err.getvalue())

    def test_a_new_pr_is_created_drafted_and_readied(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / ".git").mkdir()
            with (
                mock.patch.object(
                    dev, "_ship_open_pr", return_value=(True, None)
                ) as open_pr,
                mock.patch.object(
                    dev,
                    "_ship_pr_create",
                    return_value=(True, "https://x/pull/12"),
                ) as create,
                mock.patch.object(
                    dev, "_ship_pr_edit", return_value=True
                ) as edit,
                mock.patch.object(
                    dev, "_ship_pr_ready", return_value=True
                ) as ready,
            ):
                ok, number = dev._ship_publish_pr(
                    "topic", "Title", "Body", root
                )
            body = (root / dev.SHIP_PR_BODY_FILE).read_text()
        self.assertEqual((ok, number), (True, 12))
        self.assertIn("pull_request: https://x/pull/12", body)
        open_pr.assert_called_once_with("topic")
        self.assertEqual(create.call_args.args[2].name, "pr_body.md")
        self.assertEqual(edit.call_args.args[0], 12)
        ready.assert_called_once_with(12)

    def test_an_existing_draft_is_updated_then_readied(self):
        pr = {
            "number": 5,
            "url": "https://x/pull/5",
            "isDraft": True,
        }
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / ".git").mkdir()
            with (
                mock.patch.object(
                    dev, "_ship_open_pr", return_value=(True, pr)
                ),
                mock.patch.object(
                    dev, "_ship_pr_create"
                ) as create,
                mock.patch.object(
                    dev, "_ship_pr_edit", return_value=True
                ) as edit,
                mock.patch.object(
                    dev, "_ship_pr_ready", return_value=True
                ) as ready,
            ):
                ok, number = dev._ship_publish_pr(
                    "topic", "Title", "Body", root
                )
        self.assertEqual((ok, number), (True, 5))
        create.assert_not_called()
        self.assertEqual(edit.call_args.args[0], 5)
        ready.assert_called_once_with(5)

    def test_an_existing_ready_pr_is_not_readied(self):
        pr = {
            "number": 5,
            "url": "https://x/pull/5",
            "isDraft": False,
        }
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / ".git").mkdir()
            with (
                mock.patch.object(
                    dev, "_ship_open_pr", return_value=(True, pr)
                ),
                mock.patch.object(dev, "_ship_pr_ready") as ready,
                mock.patch.object(dev, "_ship_pr_edit", return_value=True),
            ):
                self.assertEqual(
                    dev._ship_publish_pr(
                        "topic", "Title", "Body", root
                    ),
                    (True, 5),
                )
        ready.assert_not_called()

    def test_handover_files_are_removed_after_success(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / ".git").mkdir()
            for _label, path in dev.SHIP_FILES:
                (root / path).write_text("x")
            dev._ship_remove_files(root)
            self.assertFalse(any(
                (root / path).exists() for _label, path in dev.SHIP_FILES
            ))

    def test_a_successful_ship_prints_one_line(self):
        pushed = dev.ShipPush("topic", "abc1234", "Title", "Body")
        with (
            mock.patch.object(
                dev, "_ship_commit_and_push", return_value=pushed
            ),
            mock.patch.object(dev, "_ship_merge_settings", return_value=True),
            mock.patch.object(
                dev, "_ship_publish_pr", return_value=(True, 7)
            ),
            mock.patch.object(dev, "_ship_remove_files") as remove,
            redirect_stdout(io.StringIO()) as out,
        ):
            self.assertEqual(dev._ship_real(), 0)
        self.assertEqual(
            out.getvalue().strip(),
            "git ship: ok (topic -> v0.1, PR #7 ready, abc1234)",
        )
        remove.assert_called_once_with()


class BuildShellCommandTests(unittest.TestCase):
    """`_build_shell_command` — the argv `cmd_shell` hands to `run()`."""

    def test_no_args_starts_interactive_login_shell(self):
        # No command and no -C: a bare interactive login shell.
        self.assertEqual(dev._build_shell_command([]), ["bash", "-l"])

    def test_single_argument_runs_through_login_shell(self):
        self.assertEqual(
            dev._build_shell_command(["ls"]),
            ["bash", "-l", "-c", "ls"],
        )

    def test_multiple_arguments_are_joined_verbatim(self):
        # Separate argv words (e.g. `shell ls -1d /`) become one command line.
        self.assertEqual(
            dev._build_shell_command(["ls", "-1d", "/"]),
            ["bash", "-l", "-c", "ls -1d /"],
        )

    def test_shell_syntax_in_one_argument_is_not_requoted(self):
        # Regression: a single argument containing shell syntax must reach bash
        # as-is (pipes/redirects/semicolons intact), NOT as one quoted token.
        self.assertEqual(
            dev._build_shell_command(["echo hi | wc -l"]),
            ["bash", "-l", "-c", "echo hi | wc -l"],
        )

    def test_semicolons_and_redirects_survive(self):
        cmd = dev._build_shell_command(
            ["ls /x 2>/dev/null; echo ---; grep -rl y /x 2>/dev/null"]
        )
        self.assertEqual(
            cmd,
            [
                "bash",
                "-l",
                "-c",
                "ls /x 2>/dev/null; echo ---; grep -rl y /x 2>/dev/null",
            ],
        )

    def test_leading_dash_argument_is_passed_to_the_command(self):
        # `-1d` is an argument to `ls`, not a bash option; it must land in the
        # -c string verbatim.
        self.assertEqual(
            dev._build_shell_command(["ls", "-1d", "/"]),
            ["bash", "-l", "-c", "ls -1d /"],
        )

    def test_directory_prefixes_a_cd(self):
        self.assertEqual(
            dev._build_shell_command(["pwd"], directory="components"),
            ["bash", "-l", "-c", "cd /project/components && pwd"],
        )

    def test_absolute_directory_is_used_verbatim(self):
        self.assertEqual(
            dev._build_shell_command(["pwd"], directory="/project/test"),
            ["bash", "-l", "-c", "cd /project/test && pwd"],
        )

    def test_directory_is_shell_quoted(self):
        # A directory with spaces must be quoted so the `cd` sees one argument.
        cmd = dev._build_shell_command(["pwd"], directory="a b/c")
        self.assertEqual(cmd[:3], ["bash", "-l", "-c"])
        self.assertEqual(cmd[3], "cd '/project/a b/c' && pwd")

    def test_directory_without_command_execs_interactive_login_shell(self):
        self.assertEqual(
            dev._build_shell_command([], directory="components"),
            ["bash", "-l", "-c", "cd /project/components && exec bash -l"],
        )


class SshCommandTests(unittest.TestCase):
    """`dev.py ssh` — the connection it makes to the running container."""

    def test_ssh_is_registered(self):
        self.assertIn("ssh", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["ssh"], dev.cmd_ssh)

    def test_interactive_ssh_allocates_a_tty_and_a_login_shell(self):
        self.assertEqual(
            dev._ssh_command(2222, []),
            [
                "ssh",
                "-p", "2222",
                "-o", "StrictHostKeyChecking=no",
                "-o", "UserKnownHostsFile=/dev/null",
                "-o", "LogLevel=ERROR",
                "-t",
                "dev@127.0.0.1",
                "bash -l -c 'export IDF_TOOLS_PATH=\"${IDF_TOOLS_PATH:-"
                "/opt/esp}\" && export IDF_PATH=\"${IDF_PATH:-/opt/esp/idf}\""
                " && cd /project && exec bash -l'",
            ],
        )

    def test_command_ssh_runs_in_project_through_a_login_shell(self):
        # A non-interactive command gets no TTY (so it can be piped), and the
        # ESP-IDF script is sourced explicitly because no interactive shell
        # reads ~/.bashrc; its banner goes to stderr.
        command = dev._ssh_command(2222, ["ls", "-l"])
        self.assertNotIn("-t", command)
        self.assertEqual(
            command[-1],
            "bash -l -c 'export IDF_TOOLS_PATH=\"${IDF_TOOLS_PATH:-"
            "/opt/esp}\" && export IDF_PATH=\"${IDF_PATH:-/opt/esp/idf}\""
            " && { . \"$IDF_PATH/export.sh\"; } >&2"
            " && cd /project && ls -l'",
        )

    def test_ssh_quotes_a_shell_command_string(self):
        command = dev._ssh_command(2222, ["echo hi | wc -l"])
        self.assertEqual(
            command[-1],
            "bash -l -c 'export IDF_TOOLS_PATH=\"${IDF_TOOLS_PATH:-"
            "/opt/esp}\" && export IDF_PATH=\"${IDF_PATH:-/opt/esp/idf}\""
            " && { . \"$IDF_PATH/export.sh\"; } >&2"
            " && cd /project && echo hi | wc -l'",
        )

    def test_compose_port_output_yields_the_host_port(self):
        self.assertEqual(dev._compose_ssh_port("127.0.0.1:2222\n"), 2222)
        self.assertIsNone(dev._compose_ssh_port(""))

    def test_public_keys_are_the_files_the_container_authorizes(self):
        with tempfile.TemporaryDirectory() as tmp:
            ssh_dir = Path(tmp) / ".ssh"
            ssh_dir.mkdir()
            (ssh_dir / "id_ed25519.pub").write_text("key")
            self.assertEqual(
                dev._host_ssh_public_keys(Path(tmp)),
                [ssh_dir / "id_ed25519.pub"],
            )
            self.assertEqual(dev._host_ssh_public_keys(Path(tmp) / "nope"), [])

    def test_ssh_refuses_to_run_inside_the_container(self):
        calls = []
        original_in_container, original_run = dev.is_in_container, dev.run
        err = io.StringIO()
        try:
            dev.is_in_container = lambda: True
            dev.run = lambda cmd, cwd=dev.REPO_ROOT: calls.append(cmd) or 0
            with redirect_stderr(err):
                rc = dev.cmd_ssh([])
        finally:
            dev.is_in_container, dev.run = original_in_container, original_run
        self.assertEqual(rc, 1)
        self.assertEqual(calls, [])
        self.assertIn("run this on the host", err.getvalue())

    def test_ssh_refuses_without_a_host_key(self):
        calls = []
        original_run, original_keys = dev.run, dev._host_ssh_public_keys
        err = io.StringIO()
        try:
            dev.run = lambda cmd, cwd=dev.REPO_ROOT: calls.append(cmd) or 0
            dev._host_ssh_public_keys = lambda home=None: []
            with redirect_stderr(err):
                rc = dev.cmd_ssh([])
        finally:
            dev.run, dev._host_ssh_public_keys = original_run, original_keys
        self.assertEqual(rc, 1)
        self.assertEqual(calls, [])
        self.assertIn("ssh-keygen", err.getvalue())

    def test_ssh_starts_the_container_then_connects(self):
        calls = []
        original_run, original_keys = dev.run, dev._host_ssh_public_keys
        original_port, original_wait = (
            dev._published_ssh_port, dev._wait_for_ssh
        )
        try:
            dev.run = (
                lambda cmd, cwd=dev.REPO_ROOT:
                calls.append(list(cmd)) or 0
            )
            dev._host_ssh_public_keys = lambda home=None: [Path("/k")]
            dev._published_ssh_port = lambda: 2222
            dev._wait_for_ssh = lambda port: True
            self.assertEqual(dev.cmd_ssh(["ls", "-l"]), 0)
        finally:
            dev.run = original_run
            dev._host_ssh_public_keys = original_keys
            dev._published_ssh_port = original_port
            dev._wait_for_ssh = original_wait
        self.assertEqual(
            calls[0], dev._compose_command("up", "-d", dev.DEV_SSH_SERVICE)
        )
        self.assertEqual(calls[-1], dev._ssh_command(2222, ["ls", "-l"]))


class ClionArchiveTests(unittest.TestCase):
    """`dev.py clion-archive` — seeding the Toolbox download cache."""

    def test_clion_archive_is_registered(self):
        self.assertIn("clion-archive", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["clion-archive"], dev.cmd_clion_archive)

    def test_cache_name_is_the_digest_prefix_and_filename(self):
        self.assertEqual(
            dev._clion_archive_name(
                Path("/x/CLion-2026.3.0.1.tar.gz"), "72610a58b9526dd8"
            ),
            "72610a58b-CLion-2026.3.0.1.tar.gz",
        )

    def test_destination_is_the_toolbox_download_directory(self):
        self.assertEqual(
            dev._clion_archive_destination(
                "72610a58b-CLion-2026.3.0.1.tar.gz"
            ),
            "/home/dev/.cache/JetBrains/Toolbox/download/"
            "72610a58b-CLion-2026.3.0.1.tar.gz",
        )

    def test_scp_targets_the_container_port_and_the_part_file(self):
        self.assertEqual(
            dev._scp_command(
                2222, Path("/host/CLion.tar.gz"), "/d/CLion.tar.gz.part"
            ),
            [
                "scp",
                "-P", "2222",
                "-o", "StrictHostKeyChecking=no",
                "-o", "UserKnownHostsFile=/dev/null",
                "-o", "LogLevel=ERROR",
                "/host/CLion.tar.gz",
                "dev@127.0.0.1:/d/CLion.tar.gz.part",
            ],
        )

    def test_auto_discovery_finds_the_only_download(self):
        with tempfile.TemporaryDirectory() as tmp:
            downloads = Path(tmp) / "Downloads"
            downloads.mkdir()
            archive = downloads / "CLion-2026.3.0.1.tar.gz"
            archive.write_bytes(b"archive")
            self.assertEqual(
                dev._clion_archive_candidates(Path(tmp)), [archive]
            )

    def test_auto_discovery_returns_every_match_for_the_caller(self):
        with tempfile.TemporaryDirectory() as tmp:
            downloads = Path(tmp) / "Downloads"
            downloads.mkdir()
            (downloads / "CLion-2026.2.tar.gz").write_bytes(b"a")
            (downloads / "CLion-2026.3.tar.gz").write_bytes(b"b")
            self.assertEqual(
                len(dev._clion_archive_candidates(Path(tmp))), 2
            )

    def test_stop_agent_uses_a_self_safe_pattern(self):
        calls = []
        original_run = dev.run
        try:
            dev.run = (
                lambda cmd, cwd=dev.REPO_ROOT:
                calls.append(list(cmd)) or 0
            )
            dev._stop_toolbox_agent(2222)
        finally:
            dev.run = original_run
        script = calls[0][-1]
        self.assertIn("pkill -TERM -f", script)
        self.assertIn("pkill -KILL -f", script)
        self.assertIn(dev.TOOLBOX_AGENT_REGEX, script)
        self.assertIn("[M]ainKt", script)

    def _run_seeding(self, remote_digest: str | None):
        """Run `cmd_clion_archive` against a temporary archive.

        Returns `(rc, calls, source, digest)` with the container commands
        recorded instead of executed. `remote_digest` is what the container's
        `sha256sum` reports; None means "match the local archive".
        """
        calls = []
        originals = (
            dev.run,
            dev._host_ssh_public_keys,
            dev._ensure_ssh_service,
            dev._stop_toolbox_agent,
            dev._remote_sha256,
        )
        try:
            with tempfile.TemporaryDirectory() as tmp:
                source = Path(tmp) / "CLion-2026.3.0.1.tar.gz"
                source.write_bytes(b"archive")
                digest = dev._sha256_file(source)
                dev.run = (
                    lambda cmd, cwd=dev.REPO_ROOT:
                    calls.append(list(cmd)) or 0
                )
                dev._host_ssh_public_keys = lambda home=None: [Path("/k")]
                dev._ensure_ssh_service = lambda: (0, 2222)
                dev._stop_toolbox_agent = lambda port: calls.append(
                    ["stop-agent"]
                )
                dev._remote_sha256 = lambda port, path: (
                    digest if remote_digest is None else remote_digest
                )
                rc = dev.cmd_clion_archive(str(source))
        finally:
            (
                dev.run,
                dev._host_ssh_public_keys,
                dev._ensure_ssh_service,
                dev._stop_toolbox_agent,
                dev._remote_sha256,
            ) = originals
        return rc, calls, source, digest

    def test_copies_and_renames_after_stopping_the_agent(self):
        rc, calls, source, digest = self._run_seeding(None)
        self.assertEqual(rc, 0)
        self.assertEqual(calls[0], ["stop-agent"])
        self.assertIn(
            dev._ssh_command(2222, [
                "rm", "-f",
                f"{dev.TOOLBOX_DOWNLOAD_DIR}/*.tmp",
                f"{dev.TOOLBOX_DOWNLOAD_DIR}/journal",
            ]),
            calls,
        )
        self.assertIn(
            dev._ssh_command(
                2222, ["mkdir", "-p", dev.TOOLBOX_DOWNLOAD_DIR]
            ),
            calls,
        )
        scp = next(command for command in calls if command[0] == "scp")
        part = scp[-1].split(":", 1)[1]
        name = dev._clion_archive_name(source, digest)
        destination = dev._clion_archive_destination(name)
        self.assertEqual(part, f"{destination}.part")
        self.assertIn(
            dev._ssh_command(2222, ["mv", "-f", part, destination]), calls
        )

    def test_a_failed_hash_check_removes_the_part_file(self):
        rc, calls, source, digest = self._run_seeding("0" * 64)
        self.assertEqual(rc, 1)
        name = dev._clion_archive_name(source, digest)
        part = f"{dev._clion_archive_destination(name)}.part"
        self.assertEqual(
            calls[-1], dev._ssh_command(2222, ["rm", "-f", part])
        )

    def test_no_archive_is_a_clear_error(self):
        calls = []
        originals = (
            dev.run,
            dev._host_ssh_public_keys,
            dev._clion_archive_candidates,
        )
        err = io.StringIO()
        try:
            dev.run = lambda cmd, cwd=dev.REPO_ROOT: calls.append(cmd) or 0
            dev._host_ssh_public_keys = lambda home=None: [Path("/k")]
            dev._clion_archive_candidates = lambda home=None: []
            with redirect_stderr(err):
                rc = dev.cmd_clion_archive(None)
        finally:
            (
                dev.run,
                dev._host_ssh_public_keys,
                dev._clion_archive_candidates,
            ) = originals
        self.assertEqual(rc, 1)
        self.assertEqual(calls, [])
        self.assertIn("no ~/Downloads/", err.getvalue())

    def test_several_archives_must_be_chosen_explicitly(self):
        calls = []
        originals = (
            dev.run,
            dev._host_ssh_public_keys,
            dev._clion_archive_candidates,
        )
        err = io.StringIO()
        try:
            dev.run = lambda cmd, cwd=dev.REPO_ROOT: calls.append(cmd) or 0
            dev._host_ssh_public_keys = lambda home=None: [Path("/k")]
            dev._clion_archive_candidates = lambda home=None: [
                Path("/a/CLion-2026.2.tar.gz"),
                Path("/a/CLion-2026.3.tar.gz"),
            ]
            with redirect_stderr(err):
                rc = dev.cmd_clion_archive(None)
        finally:
            (
                dev.run,
                dev._host_ssh_public_keys,
                dev._clion_archive_candidates,
            ) = originals
        self.assertEqual(rc, 1)
        self.assertEqual(calls, [])
        self.assertIn("several CLion archives", err.getvalue())


class ClionRunConfigTests(unittest.TestCase):
    """Every CLion profile, config, and module comes from the generator."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        (self.root / ".idea" / "runConfigurations").mkdir(parents=True)
        cmake = """<?xml version="1.0" encoding="UTF-8"?>
<!-- header preserved -->
<project version="4">
  <component name="CMakeSharedSettings">
    <configurations>
      <configuration PROFILE_NAME="Espressif ESP32-S3" ENABLED="true"
        CONFIG_NAME="Debug" TOOLCHAIN_NAME="Default"
        GENERATION_DIR="$PROJECT_DIR$/mcgowan/cmake-build-esp32s3"
        GENERATION_OPTIONS="-DIDF_TARGET=esp32s3 -DCMAKE_BUILD_TYPE=Debug" />
    </configurations>
  </component>
</project>
"""
        (self.root / ".idea" / "cmake.xml").write_text(cmake)
        (self.root / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.22)\n"
            "project(esp32_sensors_subprojects NONE)\n"
            "_idf_subproject(test-utility "
            "components/utility/tests/test-utility\n"
            "    build_linux \"--preview|set-target|linux\" \"build\")\n"
            "_idf_subproject(donny components/simulator/exe/donny\n"
            "    build_linux \"--preview|set-target|linux\" \"build\")\n"
            "_idf_subproject(wifi-hwsim "
            "components/simulator/exe/wifi_hwsim\n"
            "    build_linux \"--preview|set-target|linux\" \"build\")\n"
            "_idf_subproject(test-esp_timer-stub "
            "components/hal/tests/esp_timer/stub\n"
            "    build_linux \"--preview|set-target|linux\" \"build\")\n"
            "_idf_subproject(mcgowan mcgowan build_esp32s3 \"build\")\n"
        )

        def mk(rel, name, target):
            d = self.root / rel
            d.mkdir(parents=True, exist_ok=True)
            (d / "CMakeLists.txt").write_text(
                "include($ENV{IDF_PATH}/tools/cmake/project.cmake)\n"
                f"project({name})\n"
            )
            (d / "sdkconfig.defaults").write_text(
                f'CONFIG_IDF_TARGET="{target}"\n'
            )

        mk("components/utility/tests/test-utility", "test-utility", "linux")
        mk("components/simulator/exe/donny", "donny", "linux")
        mk("components/simulator/exe/wifi_hwsim", "wifi_hwsim", "linux")
        mk(
            "components/hal/tests/esp_timer/stub",
            "esp32_sensors_esp_timer_stub_tests",
            "linux",
        )
        mk("mcgowan", "mcgowan", "esp32s3")

    def test_command_is_registered(self):
        self.assertIn("clion-run-configs", dev.COMMANDS)
        self.assertIs(
            dev.COMMANDS["clion-run-configs"], dev.cmd_clion_run_configs
        )

    def test_clion_subproject_ids_parse_every_build_directory(self):
        ids = dev._clion_subproject_ids(self.root)
        self.assertEqual(
            ids,
            {
                "components/utility/tests/test-utility": "test-utility",
                "components/simulator/exe/donny": "donny",
                "components/simulator/exe/wifi_hwsim": "wifi-hwsim",
                "components/hal/tests/esp_timer/stub": "test-esp_timer-stub",
                "mcgowan": "mcgowan",
            },
        )

    def test_privileged_project_gets_no_run_configuration(self):
        by_rel = {
            descriptor["rel_dir"]: descriptor
            for descriptor in dev._clion_linux_descriptors(self.root)
        }
        self.assertNotIn("components/simulator/exe/wifi_hwsim", by_rel)
        self.assertIn("components/simulator/exe/donny", by_rel)

    def test_descriptors_capture_special_cases(self):
        by_id = {
            d["aggregate_id"]: d
            for d in dev._clion_linux_descriptors(self.root)
        }
        self.assertEqual(by_id["donny"]["profile_name"], "Linux app (donny)")
        self.assertEqual(by_id["donny"]["target_name"], "donny_build")
        self.assertEqual(
            by_id["donny"]["elf_path"],
            "components/simulator/exe/donny/build_linux/donny.elf",
        )
        self.assertEqual(
            by_id["test-esp_timer-stub"]["profile_name"],
            "Host tests (esp_timer stub)",
        )
        self.assertEqual(
            by_id["test-esp_timer-stub"]["generation_dir"],
            "$PROJECT_DIR$/components/hal/tests/esp_timer/stub/"
            "cmake-build-linux-esp-timer-stub",
        )
        self.assertEqual(
            by_id["test-esp_timer-stub"]["elf_path"],
            "components/hal/tests/esp_timer/stub/build_linux/"
            "esp32_sensors_esp_timer_stub_tests.elf",
        )
        self.assertEqual(
            by_id["test-utility"]["profile_name"],
            "Host tests (test-utility)",
        )

    def test_render_run_configuration_contains_expected_metadata(self):
        descriptor = {
            "aggregate_id": "unit-tests-linux",
            "project_name": "unit-tests-linux",
            "rel_dir": dev.UNIT_TESTS_LINUX_DIR,
            "elf_path": (
                "unit-tests/unit-tests-linux/build_linux/"
                "unit-tests-linux.elf"
            ),
            "target_name": "unit-tests-linux_build",
            "profile_name": "Host tests (unit-tests-linux)",
            "config_name": "Host tests (unit-tests-linux)",
            "generation_dir": (
                "$PROJECT_DIR$/unit-tests/unit-tests-linux/"
                "cmake-build-linux-unit-tests-linux"
            ),
            "kind": "test",
        }
        xml = dev._render_linux_run_configuration(descriptor)
        self.assertIn('name="test: unit-tests-linux"', xml)
        self.assertIn('TARGET_NAME="unit-tests-linux_build"', xml)
        self.assertIn('CONFIG_NAME="Host tests (unit-tests-linux)"', xml)
        self.assertIn(
            'RUN_PATH="$PROJECT_DIR$/unit-tests/unit-tests-linux/'
            'build_linux/unit-tests-linux.elf"',
            xml,
        )
        self.assertIn("CidrBuildBeforeRunTaskProvider$BuildBeforeRunTask", xml)

    def test_render_cmake_xml_builds_the_file_from_scratch(self):
        descriptors = dev._clion_linux_descriptors(self.root)
        self.assertTrue(descriptors, "no linux descriptors in fixture")
        rendered = dev._render_clion_cmake_xml(descriptors)
        self.assertIn("Generated by scripts/dev.py clion-run-configs",
                      rendered)
        self.assertIn('PROFILE_NAME="Espressif ESP32-S3"', rendered)
        for descriptor in descriptors:
            with self.subTest(profile=descriptor["profile_name"]):
                self.assertIn(
                    f'PROFILE_NAME="{descriptor["profile_name"]}"', rendered
                )
        self.assertEqual(
            rendered.count('BUILD_OPTIONS="-j 1"'), len(descriptors) + 1
        )
        self.assertEqual(
            rendered.index('<configuration PROFILE_NAME="Espressif ESP32-S3"'),
            rendered.index("<configuration PROFILE_NAME="),
        )
        for old in (
            '<option name="configurations"',
            "BUILD_DIR",
            "CMAKE_OPTIONS",
            "GENERATOR_NAME",
        ):
            with self.subTest(old_format=old):
                self.assertNotIn(old, rendered)
        self.assertTrue(rendered.endswith("\n"))

    def _generate(self) -> int:
        original_repo_root = dev.REPO_ROOT
        try:
            dev.REPO_ROOT = self.root
            return dev.cmd_clion_run_configs()
        finally:
            dev.REPO_ROOT = original_repo_root

    def _idea_files(self) -> dict[str, bytes]:
        return {
            path.relative_to(self.root / ".idea").as_posix():
                path.read_bytes()
            for path in (self.root / ".idea").rglob("*")
            if path.is_file()
        }

    def test_generated_map_names_match_the_inventory(self):
        configs = dev._clion_run_config_map(dev.REPO_ROOT)
        expected = {
            "build__all__container_.xml",
            "build__donny__container_.xml",
            "build__esp-idf-stability__container_.xml",
            "build__espidfcpp__container_.xml",
            "build__hal__container_.xml",
            "build__mcgowan__container_.xml",
            "build__simulator__container_.xml",
            "build__test-esp_timer-stub__container_.xml",
            "build__test-hal-stub__container_.xml",
            "build__unit-tests-linux__container_.xml",
            "debug__donny__container_.xml",
            "debug__esp-idf-stability__container_.xml",
            "debug__mcgowan__container_.xml",
            "debug__test-esp_timer-board__container_.xml",
            "debug__test-esp_timer-stub__container_.xml",
            "debug__test-hal-stub__container_.xml",
            "debug__unit-tests-esp32__container_.xml",
            "debug__unit-tests-linux__container_.xml",
            "debug__wifi_ap_death__container_.xml",
            "flash__mcgowan__container_.xml",
            "flash__test-esp_timer-board__container_.xml",
            "flash__unit-tests-esp32__container_.xml",
            "flash__wifi_ap_death__container_.xml",
            "format-check__container_.xml",
            "run__donny__container_.xml",
            "shell__container_.xml",
            "test-linux__container_.xml",
            "test__esp-idf-stability__container_.xml",
            "test__test-esp_timer-stub__container_.xml",
            "test__test-hal-stub__container_.xml",
            "test__unit-tests-linux__container_.xml",
        }
        self.assertEqual(set(configs), expected)
        self.assertEqual(len(configs), 31)

    def test_no_menuconfig_configuration_is_generated(self):
        configs = dev._clion_run_config_map(dev.REPO_ROOT)
        self.assertFalse(
            [name for name in configs if "menuconfig" in name],
            "menuconfig configuration must not be generated",
        )

    def test_no_donny_cmake_duplicate_is_generated(self):
        configs = dev._clion_run_config_map(dev.REPO_ROOT)
        self.assertNotIn("Linux_app__donny__container_CMake_.xml", configs)
        self.assertNotIn("esp32_sensors__container_CMake_.xml", configs)

    def test_on_target_projects_get_flash_and_debug_arguments(self):
        configs = dev._clion_run_config_map(self.root)
        descriptors = dev._clion_on_target_descriptors(self.root)
        self.assertTrue(descriptors, "no on-target projects in fixture")
        for descriptor in descriptors:
            subject = descriptor["subject"]
            rel_dir = descriptor["rel_dir"]
            with self.subTest(project=subject):
                flash = configs[dev._clion_run_config_filename(
                    f"flash: {subject}"
                )]
                self.assertIn(
                    f'value="python3 scripts/dev.py flash {rel_dir}"', flash
                )
                debug = configs[dev._clion_run_config_filename(
                    f"debug: {subject}"
                )]
                self.assertIn(
                    f'value="python3 scripts/dev.py debug --server {rel_dir}"',
                    debug,
                )

    def test_every_linux_executable_has_a_build_run_and_debug_trio(self):
        configs = dev._clion_run_config_map(self.root)
        descriptors = dev._clion_linux_descriptors(self.root)
        self.assertTrue(descriptors, "no linux descriptors in fixture")
        for descriptor in descriptors:
            aggregate_id = descriptor["aggregate_id"]
            verb = "run" if descriptor["kind"] == "app" else "test"
            with self.subTest(executable=aggregate_id):
                build = configs[dev._clion_run_config_filename(
                    f"build: {aggregate_id}"
                )]
                self.assertIn(
                    f'TARGET_NAME="{descriptor["target_name"]}"', build
                )
                self.assertNotIn("RUN_PATH=", build)
                own = configs[dev._clion_run_config_filename(
                    f"{verb}: {aggregate_id}"
                )]
                debug = configs[dev._clion_run_config_filename(
                    f"debug: {aggregate_id}"
                )]
                for body, expected_name in (
                    (own, f"{verb}: {aggregate_id}"),
                    (debug, f"debug: {aggregate_id}"),
                ):
                    self.assertIn(f'name="{expected_name}"', body)
                    self.assertIn(
                        f'RUN_PATH="$PROJECT_DIR$/{descriptor["elf_path"]}"',
                        body,
                    )
                    self.assertIn(
                        f'TARGET_NAME="{descriptor["target_name"]}"', body
                    )

    def test_cmd_clion_run_configs_writes_configs_and_removes_stale(self):
        run_dir = self.root / ".idea" / "runConfigurations"
        stale_new = run_dir / "build__stale__container_.xml"
        stale_old = run_dir / "Linux_ELF__stale__container.xml"
        notes = run_dir / "notes.xml"
        stale_new.write_text("old", encoding="utf-8")
        stale_old.write_text("old", encoding="utf-8")
        notes.write_text("<notes />", encoding="utf-8")
        self.assertEqual(self._generate(), 0)
        self.assertFalse(stale_new.exists())
        self.assertFalse(stale_old.exists())
        self.assertEqual(notes.read_text(encoding="utf-8"), "<notes />")
        self.assertTrue((run_dir / "run__donny__container_.xml").is_file())
        stub_config = (
            run_dir / "test__test-esp_timer-stub__container_.xml"
        )
        self.assertTrue(stub_config.is_file())
        donny = (run_dir / "run__donny__container_.xml").read_text()
        self.assertIn('TARGET_NAME="donny_build"', donny)
        cmake = (self.root / ".idea" / "cmake.xml").read_text()
        self.assertIn('PROFILE_NAME="Linux app (donny)"', cmake)
        self.assertIn('PROFILE_NAME="Host tests (esp_timer stub)"', cmake)
        self.assertIn('PROFILE_NAME="Espressif ESP32-S3"', cmake)

    def test_missing_cmake_xml_and_idea_directory_are_created(self):
        shutil.rmtree(self.root / ".idea")
        self.assertEqual(self._generate(), 0)
        self.assertTrue((self.root / ".idea" / "cmake.xml").is_file())
        self.assertTrue(
            (self.root / ".idea" / "runConfigurations").is_dir()
        )

    def test_second_run_is_byte_identical(self):
        self.assertEqual(self._generate(), 0)
        first = self._idea_files()
        self.assertEqual(self._generate(), 0)
        self.assertEqual(self._idea_files(), first)

    def test_cmd_clion_run_configs_writes_the_module(self):
        import xml.etree.ElementTree as ET

        self.assertEqual(self._generate(), 0)
        module = self.root / dev.CLION_MODULE_FILE
        self.assertTrue(module.is_file())
        root = ET.parse(module).getroot()
        prefix = "file://$MODULE_DIR$/"
        excluded = {
            (folder.get("url") or "")[len(prefix):]
            for folder in root.iter("excludeFolder")
        }
        self.assertIn(
            "components/utility/tests/test-utility/build_linux", excluded
        )
        self.assertIn(
            "components/simulator/exe/donny/build_linux_analyzer",
            excluded,
        )
        self.assertIn(dev.CLION_DB_DIRECTORY, excluded)


class ClionCompilationDatabaseTests(unittest.TestCase):
    """`clion-compdb` merges the subproject databases for CLion."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        for relative, name, target in (
            ("components/z/host", "z", "linux"),
            ("mcgowan", "mcgowan", "esp32s3"),
            ("components/a/host", "a", "linux"),
            ("components/b/board", "b", "esp32s3"),
        ):
            directory = self.root / relative
            directory.mkdir(parents=True)
            (directory / "CMakeLists.txt").write_text(
                "include($ENV{IDF_PATH}/tools/cmake/project.cmake)\n"
                f"project({name})\n"
            )
            (directory / "sdkconfig.defaults").write_text(
                f'CONFIG_IDF_TARGET="{target}"\n'
            )

    def _write_db(self, relative, target, sources, tag):
        """Write one project's database with a tag in every command."""
        build = self.root / relative / (
            dev.TEST_BUILD_DIR if target == "linux" else dev.FW_BUILD_DIR
        )
        build.mkdir(parents=True, exist_ok=True)
        database = build / "compile_commands.json"
        database.write_text(json.dumps([
            {
                "directory": str(build),
                "file": source,
                "command": f"cc -c {source} -D{tag}",
            }
            for source in sources
        ]))
        return database

    def test_command_is_registered(self):
        self.assertIn("clion-compdb", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["clion-compdb"], dev.cmd_clion_compdb)

    def test_database_order_is_firmware_board_then_host(self):
        databases = [
            self._write_db(relative, target, [], "X")
            for relative, target in (
                ("components/z/host", "linux"),
                ("components/a/host", "linux"),
                ("components/b/board", "esp32s3"),
                ("mcgowan", "esp32s3"),
            )
        ]
        # The two host projects are in path order, not creation order.
        self.assertEqual(
            [database for _, database in dev._clion_databases(self.root)],
            [databases[3], databases[2], databases[1], databases[0]],
        )

    def test_missing_database_is_skipped(self):
        database = self._write_db("mcgowan", "esp32s3", [], "FW")
        self.assertEqual(
            [path for _, path in dev._clion_databases(self.root)],
            [database],
        )

    def test_first_database_listing_a_source_wins(self):
        self._write_db("mcgowan", "esp32s3", ["/shared.cpp", "/fw.cpp"], "FW")
        self._write_db(
            "components/b/board", "esp32s3", ["/shared.cpp"], "BOARD"
        )
        self._write_db(
            "components/a/host", "linux", ["/shared.cpp", "/host.cpp"], "HOST"
        )
        entries = dev._merge_compilation_databases([
            database for _, database in dev._clion_databases(self.root)
        ])
        self.assertEqual(
            [entry["file"] for entry in entries],
            ["/shared.cpp", "/fw.cpp", "/host.cpp"],
        )
        self.assertEqual(
            entries[0]["command"], "cc -c /shared.cpp -DFW"
        )

    def test_entries_keep_their_original_command_line(self):
        database = self._write_db("mcgowan", "esp32s3", ["/fw.cpp"], "FW")
        self.assertEqual(
            dev._merge_compilation_databases([database]),
            json.loads(database.read_text()),
        )

    def test_write_replaces_the_file_with_complete_json(self):
        destination = self.root / dev.CLION_DB_DIRECTORY / (
            "compile_commands.json"
        )
        dev._write_compilation_database([{"file": "/x.cpp"}], destination)
        self.assertEqual(
            json.loads(destination.read_text()), [{"file": "/x.cpp"}]
        )
        self.assertEqual(list(destination.parent.iterdir()), [destination])

    def test_command_reports_when_no_database_exists(self):
        originals = dev.change_to_container, dev._clion_databases
        err = io.StringIO()
        try:
            dev.change_to_container = lambda *args, **kwargs: None
            dev._clion_databases = lambda: []
            with redirect_stderr(err):
                rc = dev.cmd_clion_compdb()
        finally:
            dev.change_to_container, dev._clion_databases = originals
        self.assertEqual(rc, 1)
        self.assertIn("no compile databases", err.getvalue())

    def test_command_merges_and_warns_about_unbuilt_projects(self):
        self._write_db("mcgowan", "esp32s3", ["/shared.cpp"], "FW")
        self._write_db("components/a/host", "linux", ["/host.cpp"], "HOST")
        originals = (
            dev.change_to_container,
            dev._clion_databases,
            dev.REPO_ROOT,
        )
        discover = dev._clion_databases
        err, out = io.StringIO(), io.StringIO()
        try:
            dev.change_to_container = lambda *args, **kwargs: None
            dev._clion_databases = lambda: discover(self.root)
            dev.REPO_ROOT = self.root
            with redirect_stderr(err), redirect_stdout(out):
                rc = dev.cmd_clion_compdb()
        finally:
            (
                dev.change_to_container,
                dev._clion_databases,
                dev.REPO_ROOT,
            ) = originals
        database = self.root / dev.CLION_DB_DIRECTORY / (
            "compile_commands.json"
        )
        self.assertEqual(rc, 0)
        self.assertEqual(
            [entry["file"] for entry in json.loads(database.read_text())],
            ["/shared.cpp", "/host.cpp"],
        )
        self.assertIn("components/b/board", err.getvalue())
        self.assertIn("wrote 2 entries", out.getvalue())


class ClionManualWizardTests(unittest.TestCase):
    """The injected procedure in `scripts/clion_manual_test.py`."""

    def _run(self, answers, *, launcher="/bin/clion", clion_running=False,
             on_stop=0, on_up=0, on_build=0, on_compdb=0, on_run_configs=0,
             archive_path=None, log_check=None, on_seed=0,
             remote_dir_check=None, opened_project=None):
        calls = []
        pending = iter(answers)
        if opened_project is None:
            opened_project = (
                clion_manual_test.PROJECT_OPEN_READY, "remote project ok"
            )

        def prompt(question):
            calls.append(f"PROMPT {question}")
            return next(pending)

        if log_check is None:
            def log_check():
                return True, "backend log check passed"

        if remote_dir_check is None:
            def remote_dir_check():
                calls.append("REMOTE_DIR_CHECK")
                return True, "remote project directory ok"

        code = clion_manual_test.run_manual_test(
            launcher=launcher,
            check_clion_running=(
                lambda: calls.append("CLION_CHECK") or clion_running
            ),
            stop_container=lambda: calls.append("DOWN") or on_stop,
            check_opened_project=(
                lambda: calls.append("OPEN_CHECK") or opened_project
            ),
            start_container=lambda: calls.append("UP") or on_up,
            build=lambda: calls.append("BUILD") or on_build,
            clion_compdb=lambda: calls.append("COMPDB") or on_compdb,
            clion_run_configs=(
                lambda: calls.append("RUN_CONFIGS") or on_run_configs
            ),
            launch_clion=(
                lambda command: calls.append(f"LAUNCH {command}") or 0
            ),
            prompt=prompt,
            say=calls.append,
            archive_path=archive_path,
            seed_archive=lambda: calls.append("SEED") or on_seed,
            check_backend_log=log_check,
            check_remote_project_dir=remote_dir_check,
        )
        return code, calls

    def _wait(self, statuses, answers, *, timeout_seconds=600.0):
        calls = []
        statuses = iter(statuses)
        answers = iter(answers)
        now = [0.0]

        def check():
            calls.append("OPEN_CHECK")
            return next(statuses)

        def prompt(question):
            calls.append(f"PROMPT {question}")
            return next(answers)

        ok = clion_manual_test.wait_for_remote_project(
            check,
            prompt,
            calls.append,
            timeout_seconds=timeout_seconds,
            poll_seconds=10.0,
            sleep=lambda seconds: now.__setitem__(0, now[0] + seconds),
            clock=lambda: now[0],
        )
        return ok, calls

    def test_running_clion_fails_and_aborts_before_anything_else(self):
        code, calls = self._run([], clion_running=True)
        self.assertEqual(code, 1)
        self.assertEqual(calls, [
            "CLION_CHECK",
            "FAILED: CLion is already running locally; close it and retry.",
        ])

    def test_container_is_removed_before_it_is_started(self):
        code, calls = self._run([True] * len(clion_manual_test.STEPS))
        self.assertEqual(code, 0)
        self.assertEqual(calls[0], "CLION_CHECK")
        self.assertEqual(
            calls[1], "Stopping and removing the dev container..."
        )
        self.assertLess(calls.index("DOWN"), calls.index("UP"))

    def test_container_removal_failure_stops_before_starting_it(self):
        code, calls = self._run([], on_stop=1)
        self.assertEqual(code, 1)
        self.assertIn("DOWN", calls)
        self.assertNotIn("UP", calls)
        self.assertIn(
            "FAILED: the dev container could not be stopped and removed.",
            calls,
        )

    def test_step_one_scans_the_log_before_its_prompt(self):
        code, calls = self._run([True, True, True])
        self.assertEqual(code, 0)
        self.assertIn("OPEN_CHECK", calls)
        self.assertLess(
            calls.index("OPEN_CHECK"),
            next(i for i, call in enumerate(calls)
                 if call.startswith("PROMPT ")),
        )

    def test_wrong_opened_project_fails_before_the_first_prompt(self):
        code, calls = self._run([], opened_project=(
            clion_manual_test.PROJECT_OPEN_WRONG, "opened /wrong"
        ))
        self.assertEqual(code, 1)
        self.assertIn("FAILED: the wrong project is opened in CLion.", calls)
        self.assertFalse(
            any(call.startswith("PROMPT ") for call in calls)
        )

    def test_wait_accepts_a_ready_project_without_prompting(self):
        ok, calls = self._wait([
            (clion_manual_test.PROJECT_OPEN_READY, "opened /project")
        ], [])
        self.assertTrue(ok)
        self.assertIn("OPEN_CHECK", calls)
        self.assertFalse(
            any(call.startswith("PROMPT ") for call in calls)
        )

    def test_wait_rejects_the_wrong_project_immediately(self):
        ok, calls = self._wait([
            (clion_manual_test.PROJECT_OPEN_WRONG, "opened /wrong")
        ], [])
        self.assertFalse(ok)
        self.assertIn("FAILED: the wrong project is opened in CLion.", calls)
        self.assertFalse(
            any(call.startswith("PROMPT ") for call in calls)
        )

    def test_wait_offers_more_time_after_ten_minutes(self):
        pending = [(clion_manual_test.PROJECT_OPEN_PENDING, "no project")] * 60
        ok, calls = self._wait(pending, [False])
        self.assertFalse(ok)
        self.assertTrue(
            any("wait some more" in call for call in calls)
        )
        self.assertIn("FAILED: no project was opened in 10 minutes.", calls)

    def test_wait_extends_the_deadline_when_the_user_agrees(self):
        statuses = (
            [(clion_manual_test.PROJECT_OPEN_PENDING, "no project")] * 60
            + [(clion_manual_test.PROJECT_OPEN_READY, "opened /project")]
        )
        ok, calls = self._wait(statuses, [True])
        self.assertTrue(ok)
        self.assertIn("  - opened /project", calls)
        self.assertTrue(
            any("wait some more" in call for call in calls)
        )

    def test_wait_aborts_when_the_user_declines_at_eof(self):
        pending = [(clion_manual_test.PROJECT_OPEN_PENDING, "no project")] * 60
        ok, calls = self._wait(pending, [None])
        self.assertFalse(ok)
        self.assertIn("Aborted by the user.", calls)

    def test_finder_prefers_the_environment_override(self):
        def fail_if_called(name):
            self.fail("PATH lookup must not run after an override")

        launcher = clion_manual_test.find_clion_launcher(
            env={"CLION_LAUNCHER": "/custom/clion --flag"},
            which=fail_if_called,
            home=Path("/unused"),
        )
        self.assertEqual(launcher, "/custom/clion --flag")

    def test_finder_uses_clion_from_path(self):
        launcher = clion_manual_test.find_clion_launcher(
            env={},
            which=lambda name: "/usr/bin/clion" if name == "clion" else None,
            home=Path("/unused"),
        )
        self.assertEqual(launcher, "/usr/bin/clion")

    def test_finder_falls_back_to_a_toolbox_launcher(self):
        with tempfile.TemporaryDirectory() as directory:
            home = Path(directory)
            candidate = home / clion_manual_test.TOOLBOX_LAUNCHERS[0]
            candidate.parent.mkdir(parents=True)
            candidate.write_text("")
            launcher = clion_manual_test.find_clion_launcher(
                env={}, which=lambda name: None, home=home,
            )
            self.assertEqual(launcher, str(candidate))

    def test_finder_returns_none_when_clion_is_not_installed(self):
        with tempfile.TemporaryDirectory() as directory:
            launcher = clion_manual_test.find_clion_launcher(
                env={}, which=lambda name: None, home=Path(directory),
            )
            self.assertIsNone(launcher)

    def test_prompt_rejects_invalid_answers_before_accepting_yes(self):
        answers = iter(("maybe", "YES"))
        output = io.StringIO()
        answer = clion_manual_test.prompt_yes_no(
            "Continue?",
            input_fn=lambda: next(answers),
            output=output.write,
        )
        self.assertTrue(answer)
        self.assertEqual(output.getvalue().count("Continue? [y/n]: "), 2)
        self.assertIn("Please answer 'y' or 'n'.", output.getvalue())

    def test_prompt_accepts_no(self):
        output = io.StringIO()
        answer = clion_manual_test.prompt_yes_no(
            "Continue?",
            input_fn=lambda: "n",
            output=output.write,
        )
        self.assertFalse(answer)

    def test_prompt_aborts_on_end_of_input(self):
        def end_of_input():
            raise EOFError

        output = io.StringIO()
        answer = clion_manual_test.prompt_yes_no(
            "Continue?",
            input_fn=end_of_input,
            output=output.write,
        )
        self.assertIsNone(answer)
        self.assertIn("Aborted", output.getvalue())

    def test_steps_pin_the_verified_project_hover_and_run_prompt(self):
        first_lines = clion_manual_test.STEPS[0].instructions
        self.assertTrue(
            any('project directory "/project"' in line
                for line in first_lines)
        )
        tooltip_step = clion_manual_test.STEPS[1]
        self.assertEqual(tooltip_step.label, "2")
        self.assertTrue(
            any("timer.hpp" in line for line in tooltip_step.instructions)
        )
        self.assertTrue(
            any("esp_timer_start_once" in line
                for line in tooltip_step.instructions)
        )
        self.assertTrue(
            any("Select Open Project" in line for line in first_lines)
        )
        self.assertEqual(
            clion_manual_test.STEPS[-1].prompt,
            "Did unit-tests-linux / Run execute in the dev container?",
        )

    def test_run_step_gives_the_requested_menu_instructions(self):
        instructions = clion_manual_test.STEPS[-1].instructions
        self.assertIn("Run / Run ...", instructions)
        self.assertIn("In Run/Debug configurations select choose",
                      instructions)
        self.assertIn("unit-tests-linux / Run", instructions)
        self.assertIn("Verify the project executed in the dev container",
                      instructions)
        self.assertFalse(any("Use Run to execute it" in line
                             for line in instructions))

    def test_step_labels_follow_the_tooltip_first_order(self):
        self.assertEqual(
            [step.label for step in clion_manual_test.STEPS],
            ["1", "2", "2.1", "2.2", "2.3", "3"],
        )
        fallback = clion_manual_test.STEPS[2:5]
        self.assertTrue(all(step.on_tooltip_failure for step in fallback))

    def test_setup_runs_up_build_compdb_and_run_configs_in_order(self):
        code, calls = self._run([True] * len(clion_manual_test.STEPS))
        self.assertEqual(code, 0)
        setup = [call for call in calls
                 if call in ("UP", "BUILD", "COMPDB", "RUN_CONFIGS")]
        self.assertEqual(setup, ["UP", "BUILD", "COMPDB", "RUN_CONFIGS"])
        self.assertLess(calls.index("RUN_CONFIGS"),
                        next(i for i, call in enumerate(calls)
                             if call.startswith("LAUNCH")))
        remote_checks = [call for call in calls
                         if call == "REMOTE_DIR_CHECK"]
        self.assertEqual(len(remote_checks), 2)

    def test_clean_start_uploads_archive_and_checks_the_log(self):
        def log_check():
            return True, "Toolbox log has no CLion archive download"

        code, calls = self._run(
            [True] * len(clion_manual_test.STEPS),
            archive_path="/home/dev/Downloads/CLion-2026.3.tar.gz",
            log_check=log_check,
        )
        self.assertEqual(code, 0)
        self.assertLess(calls.index("RUN_CONFIGS"), calls.index("SEED"))
        self.assertLess(calls.index("SEED"),
                        next(i for i, call in enumerate(calls)
                             if call.startswith("LAUNCH")))
        self.assertTrue(
            any("downloading should be skipped" in call for call in calls)
        )
        self.assertIn("  - Toolbox log has no CLion archive download", calls)

    def test_no_archive_shows_the_download_instruction(self):
        code, calls = self._run([True] * len(clion_manual_test.STEPS))
        self.assertEqual(code, 0)
        self.assertNotIn("SEED", calls)
        self.assertTrue(any(
            'Wait for "Downloading IDE backend..."' in call
            for call in calls
        ))

    def test_a_recorded_backend_download_fails_the_first_step(self):
        def log_check():
            return False, "Toolbox log recorded a CLion archive download"

        code, calls = self._run(
            [True] * len(clion_manual_test.STEPS),
            archive_path="/home/dev/Downloads/CLion-2026.3.tar.gz",
            log_check=log_check,
        )
        self.assertEqual(code, 1)
        self.assertIn("FAILED: the IDE backend download was not skipped.",
                      calls)

    def test_build_failure_stops_before_compdb(self):
        code, calls = self._run([], on_build=1)
        self.assertEqual(code, 1)
        self.assertIn("UP", calls)
        self.assertIn("BUILD", calls)
        self.assertNotIn("COMPDB", calls)
        self.assertIn("FAILED: the build did not complete.", calls)

    def test_compdb_failure_stops_before_run_configs(self):
        code, calls = self._run([], on_compdb=1)
        self.assertEqual(code, 1)
        self.assertNotIn("RUN_CONFIGS", calls)
        self.assertIn(
            "FAILED: the compilation database was not generated.", calls
        )

    def test_run_configs_failure_stops_before_launching_clion(self):
        code, calls = self._run([], on_run_configs=1)
        self.assertEqual(code, 1)
        self.assertFalse(any(call.startswith("LAUNCH") for call in calls))
        self.assertIn(
            "FAILED: the run/debug configurations were not generated.", calls
        )

    def test_archive_upload_failure_stops_before_launching_clion(self):
        code, calls = self._run(
            [],
            archive_path="/home/dev/Downloads/CLion-2026.3.tar.gz",
            on_seed=1,
        )
        self.assertEqual(code, 1)
        self.assertFalse(any(call.startswith("LAUNCH") for call in calls))
        self.assertIn("FAILED: the CLion backend archive was not uploaded.",
                      calls)

    def test_all_confirmed_steps_pass(self):
        code, calls = self._run([True, True, True])
        self.assertEqual(code, 0)
        self.assertIn("UP", calls)
        self.assertIn("BUILD", calls)
        self.assertIn("COMPDB", calls)
        self.assertIn("RUN_CONFIGS", calls)
        self.assertIn("LAUNCH /bin/clion", calls)
        prompts = [line for line in calls if line.startswith("PROMPT ")]
        self.assertEqual(len(prompts), 3)
        self.assertTrue(any("Step 1/6:" in line for line in calls))
        self.assertTrue(any("Step 2/6:" in line for line in calls))
        self.assertTrue(any("Step 3/6:" in line for line in calls))
        self.assertFalse(any("Step 2.1/" in line for line in calls))
        self.assertTrue(any("PASS:" in line for line in calls))

    def test_a_rejected_step_fails_and_names_the_step(self):
        code, calls = self._run([True, True, False])
        self.assertEqual(code, 1)
        self.assertIn(
            "FAILED: step 3: Run the espidfcpp linux test configuration",
            calls,
        )

    def test_tooltip_failure_runs_the_compilation_database_fallback(self):
        code, calls = self._run([True, False, True, True, True])
        self.assertEqual(code, 1)
        self.assertTrue(
            any("Step 2.1/6: Open the compilation database" in line
                for line in calls)
        )
        self.assertTrue(any("Step 2.2/6:" in line for line in calls))
        self.assertTrue(any("Step 2.3/6:" in line for line in calls))
        self.assertFalse(any("Step 3/6:" in line for line in calls))
        self.assertIn("FAILED: step 2: Verify the ESP-IDF tooltip", calls)

    def test_a_failed_fallback_step_names_its_own_number(self):
        code, calls = self._run([True, False, True, False])
        self.assertEqual(code, 1)
        self.assertIn(
            "FAILED: step 2.2: Check compilation-database path settings",
            calls,
        )

    def test_an_unanswered_step_aborts(self):
        code, calls = self._run([None])
        self.assertEqual(code, 1)
        self.assertIn("Aborted by the user.", calls)

    def test_no_launcher_stops_before_starting_anything(self):
        code, calls = self._run([], launcher=None)
        self.assertEqual(code, 1)
        self.assertNotIn("UP", calls)
        self.assertIn("DOWN", calls)
        self.assertTrue(
            any("CLION_LAUNCHER" in line for line in calls)
        )

    def test_container_failure_stops_before_launching_clion(self):
        code, calls = self._run([], on_up=1)
        self.assertEqual(code, 1)
        self.assertNotIn("BUILD", calls)
        self.assertIn("FAILED: the dev container did not start.", calls)
        self.assertFalse(any(call.startswith("LAUNCH") for call in calls))

    def test_launch_failure_stops_before_the_first_manual_step(self):
        calls = []
        code = clion_manual_test.run_manual_test(
            launcher="/bin/clion",
            check_clion_running=lambda: False,
            stop_container=lambda: 0,
            start_container=lambda: 0,
            build=lambda: 0,
            clion_compdb=lambda: 0,
            clion_run_configs=lambda: 0,
            launch_clion=lambda command: 1,
            prompt=(lambda question: self.fail("no prompt expected")),
            say=calls.append,
        )
        self.assertEqual(code, 1)
        self.assertIn("FAILED: CLion did not start.", calls)

    def test_wrong_remote_project_dir_fails_before_tooltip_prompt(self):
        def remote_dir_check():
            return False, "wrong remote project directory"

        code, calls = self._run(
            [True],
            remote_dir_check=remote_dir_check,
        )
        self.assertEqual(code, 1)
        prompts = [call for call in calls if call.startswith("PROMPT ")]
        self.assertEqual(len(prompts), 1)
        self.assertIn("FAILED: the remote project directory is incorrect.",
                      calls)

    def test_wrong_remote_project_dir_fails_before_run_prompt(self):
        results = iter([
            (True, "remote project directory ok"),
            (False, "wrong remote project directory"),
        ])

        def remote_dir_check():
            return next(results)

        code, calls = self._run(
            [True, True],
            remote_dir_check=remote_dir_check,
        )
        self.assertEqual(code, 1)
        prompts = [call for call in calls if call.startswith("PROMPT ")]
        self.assertEqual(len(prompts), 2)
        self.assertIn("FAILED: the remote project directory is incorrect.",
                      calls)


class ClionManualTestCommandTests(unittest.TestCase):
    """`dev.py clion-manual-test` host-only command wiring."""

    def test_command_is_registered_and_documented(self):
        self.assertIn("clion-manual-test", dev.COMMANDS)
        self.assertIs(
            dev.COMMANDS["clion-manual-test"],
            dev.cmd_clion_manual_test,
        )
        self.assertTrue((dev.cmd_clion_manual_test.__doc__ or "").strip())

    def test_direct_execution_delegates_to_the_dev_py_command(self):
        with mock.patch.object(dev, "cmd_clion_manual_test",
                               return_value=7) as command:
            code = clion_manual_test.main()
        self.assertEqual(code, 7)
        command.assert_called_once_with()

    def test_command_is_listed_in_help(self):
        output = subprocess.run(
            (sys.executable, str(dev.REPO_ROOT / "scripts" / "dev.py"),
             "--help"),
            cwd=dev.REPO_ROOT, capture_output=True, text=True, check=True,
        ).stdout
        self.assertIn("clion-manual-test", output)
        self.assertIn("Start CLion and guide", output)

    def test_command_refuses_to_run_inside_the_container(self):
        err = io.StringIO()
        with mock.patch.object(dev, "is_in_container", return_value=True), \
                mock.patch.object(dev, "run_manual_test") as wizard, \
                redirect_stderr(err):
            code = dev.cmd_clion_manual_test()
        self.assertEqual(code, 1)
        wizard.assert_not_called()
        self.assertIn("run this on the host", err.getvalue())

    def test_command_refuses_to_run_on_ci(self):
        err = io.StringIO()
        with mock.patch.object(dev, "is_in_container", return_value=False), \
                mock.patch.dict(dev.os.environ, {"CI": "true"}), \
                mock.patch.object(dev, "run_manual_test") as wizard, \
                redirect_stderr(err):
            code = dev.cmd_clion_manual_test()
        self.assertEqual(code, 1)
        wizard.assert_not_called()
        self.assertIn("refusing to run on CI", err.getvalue())

    def test_missing_launcher_fails_before_the_wizard_runs(self):
        err = io.StringIO()
        with mock.patch.dict(dev.os.environ, {}, clear=True), \
                mock.patch.object(dev, "is_in_container",
                                  return_value=False), \
                mock.patch.object(dev, "find_clion_launcher",
                                  return_value=None), \
                mock.patch.object(dev, "run_manual_test") as wizard, \
                redirect_stderr(err):
            code = dev.cmd_clion_manual_test()
        self.assertEqual(code, 1)
        wizard.assert_not_called()
        self.assertIn("no CLion launcher", err.getvalue())

    def test_command_wires_the_host_only_steps(self):
        with mock.patch.dict(dev.os.environ, {}, clear=True), \
                mock.patch.object(dev, "is_in_container",
                                  return_value=False), \
                mock.patch.object(dev, "find_clion_launcher",
                                  return_value="/bin/clion"), \
                mock.patch.object(dev, "_clion_archive_candidates",
                                  return_value=[]), \
                mock.patch.object(dev, "run_manual_test",
                                  return_value=0) as wizard:
            code = dev.cmd_clion_manual_test()
        self.assertEqual(code, 0)
        arguments = wizard.call_args.kwargs
        self.assertEqual(arguments["launcher"], "/bin/clion")
        self.assertIs(arguments["check_clion_running"],
                      dev._local_clion_is_running)
        self.assertIs(arguments["launch_clion"], dev._launch_clion)
        self.assertIs(arguments["prompt"], dev.prompt_yes_no)
        self.assertIsNone(arguments["archive_path"])
        self.assertIs(arguments["check_backend_log"],
                      dev._backend_download_log_check)
        self.assertIs(arguments["check_remote_project_dir"],
                      dev._remote_project_dir_log_check)
        self.assertIs(arguments["check_opened_project"],
                      dev._opened_project_log_check)

        with mock.patch.object(dev, "_dev_py_command",
                               return_value=0) as command:
            self.assertEqual(arguments["stop_container"](), 0)
            command.assert_called_once_with("down")
        with mock.patch.object(dev, "_dev_py_command",
                               return_value=0) as command:
            self.assertEqual(arguments["start_container"](), 0)
            command.assert_called_once_with("up")
        with mock.patch.object(dev, "_dev_py_command",
                               return_value=0) as command:
            self.assertEqual(arguments["build"](), 0)
            command.assert_called_once_with("build")
        with mock.patch.object(dev, "_dev_py_command",
                               return_value=0) as command:
            self.assertEqual(arguments["clion_compdb"](), 0)
            command.assert_called_once_with("clion-compdb")
        with mock.patch.object(dev, "_dev_py_command",
                               return_value=0) as command:
            self.assertEqual(arguments["clion_run_configs"](), 0)
            command.assert_called_once_with("clion-run-configs")

    def test_cmdline_names_clion_matches_install_paths(self):
        cmdlines = (
            "/bin/bash\0/home/u/.local/share/JetBrains/Toolbox/"
            "scripts/clion\0",
            "/home/u/.local/share/JetBrains/Toolbox/apps/clion/bin/clion\0",
            "/home/u/.local/share/JetBrains/Toolbox/scripts/clion1\0",
            "/opt/clion/bin/clion\0",
        )
        for cmdline in cmdlines:
            with self.subTest(cmdline=cmdline):
                self.assertTrue(dev._cmdline_names_clion(cmdline))

    def test_cmdline_names_clion_ignores_the_manual_test_command(self):
        self.assertFalse(dev._cmdline_names_clion(
            "/usr/bin/python3\0/repo/scripts/dev.py\0"
            "clion-manual-test\0"
        ))

    def test_local_clion_is_running_scans_proc_and_skips_self(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            own = root / "100"
            own.mkdir()
            (own / "cmdline").write_bytes(
                b"/usr/bin/python3\0/repo/scripts/dev.py\0"
                b"clion-manual-test\0"
            )
            other = root / "200"
            other.mkdir()
            (other / "cmdline").write_bytes(b"/usr/bin/bash\0")
            self.assertFalse(dev._local_clion_is_running(root, own_pid=100))

            (other / "cmdline").write_bytes(
                b"/home/u/.local/share/JetBrains/Toolbox/"
                b"apps/clion/bin/clion\0"
            )
            self.assertTrue(dev._local_clion_is_running(root, own_pid=100))

    def test_local_clion_is_running_handles_a_missing_proc(self):
        self.assertFalse(dev._local_clion_is_running(Path("/no/such/proc")))

    def test_opened_project_verdict_separates_pending_ready_and_wrong(self):
        status, detail = dev._opened_project_verdict("no serverMode here")
        self.assertEqual(status, clion_manual_test.PROJECT_OPEN_PENDING)
        self.assertIn("no remote project directory", detail)

        status, detail = dev._opened_project_verdict(
            "with [/bin/clion, serverMode, /project]\n"
        )
        self.assertEqual(status, clion_manual_test.PROJECT_OPEN_READY)
        self.assertIn("/project", detail)

        status, detail = dev._opened_project_verdict(
            "with [/bin/clion, serverMode, /project/.clion]\n"
        )
        self.assertEqual(status, clion_manual_test.PROJECT_OPEN_WRONG)
        self.assertIn("/project/.clion", detail)

    def test_opened_project_log_check_reads_the_toolbox_log(self):
        completed = subprocess.CompletedProcess(
            args=[], returncode=0,
            stdout="with [/bin/clion, serverMode, /project]\n",
            stderr="",
        )
        with mock.patch.object(dev, "subprocess") as subprocess_mod:
            subprocess_mod.run.return_value = completed
            status, detail = dev._opened_project_log_check()
        self.assertEqual(status, clion_manual_test.PROJECT_OPEN_READY)
        self.assertIn("/project", detail)

    def test_opened_project_log_check_treats_a_read_error_as_pending(self):
        completed = subprocess.CompletedProcess(
            args=[], returncode=1, stdout="", stderr="no such file",
        )
        with mock.patch.object(dev, "subprocess") as subprocess_mod:
            subprocess_mod.run.return_value = completed
            status, detail = dev._opened_project_log_check()
        self.assertEqual(status, clion_manual_test.PROJECT_OPEN_PENDING)
        self.assertIn("no such file", detail)

    def test_remote_project_dir_verdict_accepts_project_root(self):
        stdout = (
            "INFO ... with [/bin/clion, serverMode, /project/.clion]\n"
            "INFO ... with [/bin/clion, serverMode, /project]\n"
        )
        ok, detail = dev._remote_project_dir_verdict(stdout)
        self.assertTrue(ok)
        self.assertIn("/project", detail)

    def test_remote_project_dir_verdict_rejects_wrong_directory(self):
        stdout = (
            "INFO ... with [/bin/clion, serverMode, /project/.clion]\n"
        )
        ok, detail = dev._remote_project_dir_verdict(stdout)
        self.assertFalse(ok)
        self.assertIn("/project/.clion", detail)
        self.assertIn("expected `/project`", detail)

    def test_remote_project_dir_verdict_requires_evidence(self):
        ok, detail = dev._remote_project_dir_verdict("no serverMode here")
        self.assertFalse(ok)
        self.assertIn("no remote project directory", detail)

    def test_remote_project_dir_log_check_reads_the_toolbox_log(self):
        completed = subprocess.CompletedProcess(
            args=[], returncode=0,
            stdout="with [/bin/clion, serverMode, /project]\n",
            stderr="",
        )
        with mock.patch.object(dev, "subprocess") as subprocess_mod:
            subprocess_mod.run.return_value = completed
            ok, detail = dev._remote_project_dir_log_check()
        self.assertTrue(ok)
        self.assertIn("/project", detail)

    def test_command_passes_the_only_archive_to_the_wizard(self):
        archive = Path("/home/marcpawl/Downloads/CLion-2026.3.tar.gz")
        with mock.patch.dict(dev.os.environ, {}, clear=True), \
                mock.patch.object(dev, "is_in_container",
                                  return_value=False), \
                mock.patch.object(dev, "find_clion_launcher",
                                  return_value="/bin/clion"), \
                mock.patch.object(dev, "_clion_archive_candidates",
                                  return_value=[archive]), \
                mock.patch.object(dev, "run_manual_test",
                                  return_value=0) as wizard:
            self.assertEqual(dev.cmd_clion_manual_test(), 0)
        self.assertEqual(wizard.call_args.kwargs["archive_path"],
                         str(archive))
        with mock.patch.object(dev, "_dev_py_command",
                               return_value=0) as command:
            self.assertEqual(
                wizard.call_args.kwargs["seed_archive"](), 0,
            )
            command.assert_called_once_with("clion-archive")

    def test_several_archives_are_rejected_before_the_wizard(self):
        err = io.StringIO()
        archives = [
            Path("/home/marcpawl/Downloads/CLion-2026.2.tar.gz"),
            Path("/home/marcpawl/Downloads/CLion-2026.3.tar.gz"),
        ]
        with mock.patch.dict(dev.os.environ, {}, clear=True), \
                mock.patch.object(dev, "is_in_container",
                                  return_value=False), \
                mock.patch.object(dev, "find_clion_launcher",
                                  return_value="/bin/clion"), \
                mock.patch.object(dev, "_clion_archive_candidates",
                                  return_value=archives), \
                mock.patch.object(dev, "run_manual_test") as wizard, \
                redirect_stderr(err):
            code = dev.cmd_clion_manual_test()
        self.assertEqual(code, 1)
        wizard.assert_not_called()
        self.assertIn("several CLion archives", err.getvalue())

    def test_launch_helper_starts_clion_detached(self):
        with mock.patch.object(dev.subprocess, "Popen") as popen:
            code = dev._launch_clion("/opt/clion/bin/clion --flag")
        self.assertEqual(code, 0)
        popen.assert_called_once_with(
            ["/opt/clion/bin/clion", "--flag"],
            cwd=dev.REPO_ROOT, start_new_session=True,
        )

    def test_launch_helper_reports_an_empty_launcher(self):
        err = io.StringIO()
        with redirect_stderr(err):
            code = dev._launch_clion("   ")
        self.assertEqual(code, 1)
        self.assertIn("empty CLion launcher", err.getvalue())

    def test_launch_helper_reports_a_failed_start(self):
        err = io.StringIO()
        with mock.patch.object(dev.subprocess, "Popen",
                               side_effect=OSError("not found")), \
                redirect_stderr(err):
            code = dev._launch_clion("/bin/clion")
        self.assertEqual(code, 1)
        self.assertIn("could not start CLion", err.getvalue())

    def test_dev_py_command_uses_the_documented_entry_point(self):
        with mock.patch.object(dev, "run", return_value=0) as runner:
            code = dev._dev_py_command("up")
        self.assertEqual(code, 0)
        runner.assert_called_once_with([
            sys.executable,
            str(dev.REPO_ROOT / "scripts" / "dev.py"),
            "up",
        ])

    def test_backend_log_check_accepts_a_reused_cached_archive(self):
        log = (
            "INFO FileDownloaderImpl File "
            "/home/dev/.cache/JetBrains/Toolbox/download/"
            "72610a58b-CLion-2026.3.0.1.tar.gz will be reused as a "
            "cached previous download of "
            "https://download.jetbrains.com/cpp/CLion-2026.3.0.1.tar.gz\n"
            "INFO VerificationStateWorkerKt Correct checksum for "
            "/home/dev/.cache/JetBrains/Toolbox/download/"
            "72610a58b-CLion-2026.3.0.1.tar.gz (sha256)\n"
        )
        result = mock.Mock(returncode=0, stdout=log, stderr="")
        with mock.patch.object(dev.subprocess, "run",
                               return_value=result) as runner:
            skipped, detail = dev._backend_download_log_check()
        self.assertTrue(skipped)
        self.assertIn("reused from cache", detail)
        runner.assert_called_once_with(
            dev._compose_command(
                "exec", "-T", "dev", "cat", dev.TOOLBOX_LOG,
            ),
            cwd=dev.REPO_ROOT, capture_output=True, text=True,
        )

    def test_backend_log_check_accepts_a_local_checksum_line(self):
        log = (
            "INFO VerificationStateWorkerKt Correct checksum for "
            "/home/dev/.cache/JetBrains/Toolbox/download/"
            "72610a58b-CLion-2026.3.0.1.tar.gz (sha256)\n"
        )
        result = mock.Mock(returncode=0, stdout=log, stderr="")
        with mock.patch.object(dev.subprocess, "run", return_value=result):
            skipped, detail = dev._backend_download_log_check()
        self.assertTrue(skipped)
        self.assertIn("reused from cache", detail)

    def test_backend_log_check_rejects_a_remote_download(self):
        log = (
            "INFO FileDownloaderImpl Downloading "
            "https://download.jetbrains.com/cpp/CLion-2026.3.0.1.tar.gz\n"
        )
        result = mock.Mock(returncode=0, stdout=log, stderr="")
        with mock.patch.object(dev.subprocess, "run", return_value=result):
            skipped, detail = dev._backend_download_log_check()
        self.assertFalse(skipped)
        self.assertIn("recorded a CLion archive download", detail)

    def test_backend_log_check_rejects_a_remote_checksum_line(self):
        log = (
            "INFO VerificationStateWorkerKt Correct checksum for "
            "https://download.jetbrains.com/cpp/CLion-2026.3.0.1.tar.gz "
            "(sha256)\n"
        )
        result = mock.Mock(returncode=0, stdout=log, stderr="")
        with mock.patch.object(dev.subprocess, "run", return_value=result):
            skipped, detail = dev._backend_download_log_check()
        self.assertFalse(skipped)
        self.assertIn("recorded a CLion archive download", detail)

    def test_backend_log_check_requires_reuse_evidence(self):
        result = mock.Mock(
            returncode=0,
            stdout="INFO DownloadManagerImpl Starting to clean\n",
            stderr="",
        )
        with mock.patch.object(dev.subprocess, "run", return_value=result):
            skipped, detail = dev._backend_download_log_check()
        self.assertFalse(skipped)
        self.assertIn("no evidence", detail)

    def test_backend_log_check_reports_an_unreadable_log(self):
        result = mock.Mock(returncode=1, stdout="", stderr="no such file")
        with mock.patch.object(dev.subprocess, "run", return_value=result):
            skipped, detail = dev._backend_download_log_check()
        self.assertFalse(skipped)
        self.assertIn("could not read", detail)


class ClionDatabaseProjectConfigTests(unittest.TestCase):
    """The committed `.clion/.idea` project config works in a fresh clone."""

    SHARED = (
        ".clion/.idea/.gitignore",
        ".clion/.idea/editor.xml",
        ".clion/.idea/misc.xml",
        ".clion/.idea/vcs.xml",
    )

    def test_shared_files_are_tracked(self):
        for relative in self.SHARED:
            result = subprocess.run(
                ("git", "ls-files", "--error-unmatch", relative),
                cwd=dev.REPO_ROOT, capture_output=True, text=True,
            )
            with self.subTest(path=relative):
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_shared_files_are_not_ignored(self):
        result = subprocess.run(
            ("git", "check-ignore", "--no-index", *self.SHARED),
            cwd=dev.REPO_ROOT, capture_output=True, text=True,
        )
        self.assertEqual(result.returncode, 1, result.stdout)

    def test_generated_files_are_ignored(self):
        result = subprocess.run(
            ("git", "check-ignore", ".clion/compile_commands.json",
             ".clion/.idea/workspace.xml"),
            cwd=dev.REPO_ROOT, capture_output=True, text=True,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        ignored = set(result.stdout.splitlines())
        self.assertIn(".clion/compile_commands.json", ignored)
        self.assertIn(".clion/.idea/workspace.xml", ignored)

    def test_misc_maps_the_content_root_to_the_project_mount(self):
        import xml.etree.ElementTree as ET

        misc = dev.REPO_ROOT / ".clion" / ".idea" / "misc.xml"
        root = ET.parse(misc).getroot()
        settings = root.find("./component[@name='CompDBSettings']")
        self.assertIsNotNone(settings)
        external = settings.find(
            "./option[@name='linkedExternalProjectsSettings']"
            "/CompDBProjectSettings/option[@name='externalProjectPath']"
        )
        self.assertIsNotNone(external)
        self.assertEqual(external.get("value"), "$PROJECT_DIR$")

        workspace = root.find("./component[@name='CompDBWorkspace']")
        self.assertIsNotNone(workspace)
        self.assertEqual(workspace.get("PROJECT_DIR"), "$PROJECT_DIR$")
        content_root = workspace.find("contentRoot")
        self.assertIsNotNone(content_root)
        self.assertEqual(content_root.get("DIR"), "$PROJECT_DIR$/..")


class ResolveContainerDirectoryTests(unittest.TestCase):
    """`_resolve_container_directory` — `shell -C DIR` path handling."""

    def test_relative_is_resolved_under_project_root(self):
        self.assertEqual(
            dev._resolve_container_directory("components"),
            "/project/components",
        )

    def test_nested_relative_is_resolved_under_project_root(self):
        self.assertEqual(
            dev._resolve_container_directory("test/build_linux"),
            "/project/test/build_linux",
        )

    def test_absolute_is_used_verbatim(self):
        self.assertEqual(
            dev._resolve_container_directory("/project/test"),
            "/project/test",
        )

    def test_absolute_below_root_is_used_verbatim(self):
        self.assertEqual(dev._resolve_container_directory("/tmp"), "/tmp")


class SubprojectBuildTests(unittest.TestCase):
    """Subproject layout: `_idf()`, `build` argument parsing, root build."""

    def test_every_project_is_discovered_with_its_target(self):
        # Discovery (not a table) defines the subprojects, for both targets:
        # the ESP32-S3 firmware and board tests, and every host (`linux`)
        # project.
        self.assertEqual(
            {
                (project.directory.relative_to(dev.REPO_ROOT).as_posix(),
                 project.target)
                for project in dev._discover_projects(dev.REPO_ROOT)
            },
            {
                ("mcgowan", "esp32s3"),
                ("components/hal/tests/test-hal-stub", "linux"),
                ("components/simulator/exe/donny", "linux"),
                (dev.WIFI_HWSIM_DIR, "linux"),
                (dev.DONNY_HWSIM_DIR, "linux"),
                ("components/hal/tests/esp_timer/stub", "linux"),
                ("components/hal/tests/esp_timer/board", "esp32s3"),
                ("components/espidfcpp/tests/wifi_ap_death", "esp32s3"),
                (dev.ESP_IDF_STABILITY_DIR, "linux"),
                (dev.UNIT_TESTS_LINUX_DIR, "linux"),
                (dev.UNIT_TESTS_ESP32_DIR, "esp32s3"),
            },
        )

    def test_a_build_selection_follows_the_platform_layers(self):
        projects = dev._build_directories([dev.REPO_ROOT])
        self.assertEqual(
            [dev._repo_relative(path) for path in projects],
            [
                dev.ESP_IDF_STABILITY_DIR,
                dev.HAL_STUB_TEST_DIR,
                "components/hal/tests/esp_timer/board",
                dev.ESP_TIMER_STUB_DIR,
                "components/espidfcpp/tests/wifi_ap_death",
                dev.FIRMWARE_DIR,
                dev.DONNY_DIR,
                dev.WIFI_HWSIM_DIR,
                dev.DONNY_HWSIM_DIR,
                dev.UNIT_TESTS_LINUX_DIR,
                dev.UNIT_TESTS_ESP32_DIR,
            ],
        )

    def test_idf_runs_in_subproject_with_build_tree_inside_it(self):
        self.assertEqual(
            dev._idf("mcgowan", "build_esp32s3", "build"),
            [
                "idf.py",
                "-C", "mcgowan",
                "-B", "mcgowan/build_esp32s3",
                "build",
            ],
        )

    def test_idf_passes_flash_monitor_through_in_order(self):
        self.assertEqual(
            dev._idf("mcgowan", "build_esp32s3", "flash", "monitor")[5:],
            ["flash", "monitor"],
        )

    def test_configured_target_comes_from_the_build_cache(self):
        with tempfile.TemporaryDirectory() as temporary:
            build_dir = Path(temporary)
            self.assertIsNone(dev._configured_target(build_dir))
            (build_dir / "CMakeCache.txt").write_text(
                "# generated\nIDF_TARGET:STRING=linux\n", encoding="utf-8"
            )
            self.assertEqual(dev._configured_target(build_dir), "linux")

    def test_set_target_is_needed_only_for_a_new_or_mismatched_tree(self):
        with tempfile.TemporaryDirectory() as temporary:
            build_dir = Path(temporary)
            self.assertTrue(dev._needs_set_target(build_dir, "linux"))
            (build_dir / "CMakeCache.txt").write_text(
                "IDF_TARGET:STRING=esp32s3\n", encoding="utf-8"
            )
            self.assertTrue(dev._needs_set_target(build_dir, "linux"))
            (build_dir / "CMakeCache.txt").write_text(
                "IDF_TARGET:STRING=linux\n", encoding="utf-8"
            )
            self.assertFalse(dev._needs_set_target(build_dir, "linux"))

    def test_build_climbs_from_a_component_directory(self):
        # The reported case: `dev.py build .` inside a component directory.
        # The component is not an ESP-IDF project, so it cannot run the
        # command; the nearest parent that can (the consolidated driver) builds
        # instead.
        component = (
            dev.REPO_ROOT / "unit-tests" / "unit-tests-linux" / "main"
        )
        self.assertTrue(component.is_dir())
        calls = []

        def fake_run(cmd, cwd=dev.REPO_ROOT):
            calls.append(list(cmd))
            return 0

        err = io.StringIO()
        with (
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(dev, "_ensure_submodules", return_value=0),
            mock.patch.object(dev, "_needs_set_target", return_value=True),
            mock.patch.object(dev, "run", fake_run),
            redirect_stderr(err),
        ):
            self.assertEqual(dev.cmd_build([str(component)]), 0)
        self.assertIn("No ESP-IDF projects", err.getvalue())
        self.assertIn("using its parent", err.getvalue())
        suite = dev.UNIT_TESTS_LINUX_DIR
        self.assertEqual(
            calls,
            [
                dev._idf(
                    suite, dev.TEST_BUILD_DIR,
                    "-DTHERMO_GCC_ANALYZER=OFF", "--preview",
                    "set-target", "linux",
                ),
                dev._idf(
                    suite, dev.TEST_BUILD_DIR,
                    "-DTHERMO_GCC_ANALYZER=OFF", "build",
                ),
            ],
        )

    def test_no_arguments_selects_everything(self):
        # An empty selection is what `build` and `test` read as "all".
        self.assertEqual(dev._parse_directories([]), [])

    def test_directories_are_resolved_against_the_caller(self):
        self.assertEqual(
            dev._parse_directories(["components/utility"], cwd=dev.REPO_ROOT),
            [(dev.REPO_ROOT / "components" / "utility").resolve()],
        )

    def test_directory_arguments_are_reordered_by_layer(self):
        utility = (dev.REPO_ROOT / "components" / "utility").resolve()
        firmware = (dev.REPO_ROOT / dev.FIRMWARE_DIR).resolve()
        self.assertEqual(
            dev._parse_directories(
                [str(firmware), "components/utility"], cwd=dev.REPO_ROOT
            ),
            [utility, firmware],
        )

    def test_a_host_absolute_path_is_accepted(self):
        components = dev.REPO_ROOT / "components"
        self.assertEqual(
            dev._parse_directories([str(components)]), [components]
        )

    def test_a_container_path_is_mapped_onto_the_repository(self):
        self.assertEqual(
            dev._parse_directories(["/project/components"]),
            [(dev.REPO_ROOT / "components").resolve()],
        )

    def test_a_non_directory_argument_is_rejected(self):
        # Fail loudly instead of silently building nothing.
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(
                dev._parse_directories(["bogus"], cwd=dev.REPO_ROOT)
            )
        self.assertIn("bogus", err.getvalue())

    def test_start_directory_is_the_caller_inside_the_repository(self):
        components = dev.REPO_ROOT / "components"
        self.assertEqual(
            dev._start_directory(cwd=components), components
        )

    def test_start_directory_outside_the_repository_is_rejected(self):
        # A caller outside the tree named nothing to operate on, so say so
        # instead of silently building the whole repository.
        self.assertIsNone(
            dev._start_directory(cwd=dev.REPO_ROOT.parent)
        )

    def test_root_build_configures_then_builds_all_subprojects(self):
        # The root cache can be older than the checkout, so dev.py always
        # passes the current subproject list explicitly.
        self.assertEqual(
            dev._root_build_commands(),
            [
                [
                    "cmake",
                    "-S", ".",
                    "-B", dev.ROOT_BUILD_DIR,
                    f"-DSUBPROJECTS={';'.join(dev.ROOT_SUBPROJECTS)}",
                    "-DTHERMO_GCC_ANALYZER=OFF",
                ],
                ["cmake", "--build", dev.ROOT_BUILD_DIR],
            ],
        )

    def test_root_build_overwrites_a_stale_subprojects_cache(self):
        # The root CMakeLists rejects names that no longer exist, so a cache
        # from an older checkout must be replaced on every configure instead
        # of relying on the default value.
        text = (dev.REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        block = text.split("set(KNOWN_SUBPROJECTS", 1)[1].split(")", 1)[0]
        known = set(block.split())
        configure = dev._root_build_commands()[0]
        defines = [arg for arg in configure
                   if arg.startswith("-DSUBPROJECTS=")]
        self.assertEqual(len(defines), 1)
        self.assertEqual(
            set(defines[0].removeprefix("-DSUBPROJECTS=").split(";")),
            known,
        )

    def test_root_build_commands_use_the_named_subprojects(self):
        self.assertIn(
            "-DSUBPROJECTS=mcgowan",
            dev._root_build_commands(("mcgowan",))[0],
        )

    def test_build_parser_defaults_the_analyzer_off(self):
        args = dev._build_parser().parse_args(["build", "mcgowan"])
        self.assertFalse(args.analyzer)
        self.assertEqual(args.directories, ["mcgowan"])

    def test_build_parser_accepts_analyzer_values(self):
        parser = dev._build_parser()
        self.assertFalse(parser.parse_args(
            ["build", "--analyzer=false", "mcgowan"]
        ).analyzer)
        self.assertTrue(parser.parse_args(
            ["build", "--analyzer=true", "mcgowan"]
        ).analyzer)
        self.assertFalse(parser.parse_args(
            ["build", "--analyzer=OFF"]
        ).analyzer)

    def test_bare_analyzer_does_not_consume_a_directory(self):
        argv = dev._normalize_analyzer_argv(
            ["dev.py", "build", "--analyzer", "mcgowan"]
        )
        self.assertEqual(
            argv, ["dev.py", "build", "--analyzer=true", "mcgowan"]
        )
        args = dev._build_parser().parse_args(argv[1:])
        self.assertTrue(args.analyzer)
        self.assertEqual(args.directories, ["mcgowan"])

    def test_last_analyzer_value_wins(self):
        parser = dev._build_parser()
        self.assertTrue(parser.parse_args(dev._normalize_analyzer_argv(
            ["build", "--analyzer=false", "--analyzer=true"]
        )).analyzer)
        self.assertFalse(parser.parse_args(dev._normalize_analyzer_argv(
            ["build", "--analyzer=true", "--analyzer=false"]
        )).analyzer)

    def test_analyzer_command_runs_the_driver_on_the_build_tree(self):
        build_dir = dev.REPO_ROOT / "mcgowan" / dev.FW_ANALYZER_BUILD_DIR
        self.assertEqual(
            dev._analyzer_command(build_dir),
            [
                sys.executable,
                str(dev.REPO_ROOT / dev.ANALYZER_SCRIPT),
                str(build_dir),
            ],
        )

    def test_analyzer_build_dir_is_separate_from_the_normal_tree(self):
        self.assertEqual(dev._analyzer_build_dir("linux"),
                         dev.TEST_ANALYZER_BUILD_DIR)
        self.assertEqual(dev._analyzer_build_dir("esp32s3"),
                         dev.FW_ANALYZER_BUILD_DIR)
        self.assertNotEqual(dev.TEST_ANALYZER_BUILD_DIR, dev.TEST_BUILD_DIR)
        self.assertNotEqual(dev.FW_ANALYZER_BUILD_DIR, dev.FW_BUILD_DIR)

    def test_analyzer_build_reconfigures_then_runs_only_the_driver(self):
        calls = []

        def fake_run(cmd, cwd=dev.REPO_ROOT):
            calls.append(list(cmd))
            return 0

        with (
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(dev, "_ensure_submodules", return_value=0),
            mock.patch.object(dev, "run", fake_run),
        ):
            self.assertEqual(
                dev.cmd_build([str(dev.REPO_ROOT / "mcgowan")],
                              analyzer=True),
                0,
            )
        build_dir = (
            dev.REPO_ROOT / "mcgowan" / dev.FW_ANALYZER_BUILD_DIR
        )
        self.assertEqual(
            calls,
            [
                dev._idf(
                    "mcgowan", dev.FW_ANALYZER_BUILD_DIR,
                    "-DTHERMO_GCC_ANALYZER=ON", "reconfigure",
                ),
                dev._analyzer_command(build_dir),
            ],
        )
        self.assertFalse(any("build" in cmd for cmd in calls))

    def test_root_analyzer_visits_every_discovered_project(self):
        calls = []

        def fake_run(cmd, cwd=dev.REPO_ROOT):
            calls.append(list(cmd))
            return 0

        with (
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(dev, "_ensure_submodules", return_value=0),
            mock.patch.object(dev, "run", fake_run),
        ):
            self.assertEqual(dev.cmd_build([], analyzer=True), 0)
        projects = dev._discover_projects(dev.REPO_ROOT)
        reconfigures = [cmd for cmd in calls if "reconfigure" in cmd]
        drivers = [
            cmd for cmd in calls
            if any(dev.ANALYZER_SCRIPT in word for word in cmd)
        ]
        self.assertEqual(len(reconfigures), len(projects))
        self.assertEqual(len(drivers), len(projects))
        self.assertFalse(any("build" in cmd for cmd in calls))

    def test_firmware_binary_is_named_after_the_project(self):
        # The ESP-IDF project name (mcgowan/) determines the app binary name.
        self.assertEqual(dev.FW_BINARY, "mcgowan.bin")
        self.assertEqual(dev.FIRMWARE_DIR, "mcgowan")
        firmware = dev._project_at(dev.REPO_ROOT / dev.FIRMWARE_DIR)
        self.assertIsNotNone(firmware)
        self.assertEqual(firmware.name, "mcgowan")
        self.assertEqual(firmware.target, "esp32s3")

    def test_every_discovered_project_is_an_espidf_project(self):
        for project in dev._discover_projects(dev.REPO_ROOT):
            with self.subTest(project=project.directory):
                cmake = project.directory / "CMakeLists.txt"
                self.assertIn(
                    dev.ESPIDF_PROJECT_MARKER, cmake.read_text()
                )

    def test_root_is_not_an_espidf_project(self):
        # The root aggregates subprojects with plain CMake; it must not
        # include ESP-IDF's project.cmake (which would make it a project).
        root_cmake = (dev.REPO_ROOT / "CMakeLists.txt").read_text()
        self.assertNotIn(dev.ESPIDF_PROJECT_MARKER, root_cmake)
        # Discovery must not report the repository root as a project.
        directories = {
            project.directory
            for project in dev._discover_projects(dev.REPO_ROOT)
        }
        self.assertNotIn(dev.REPO_ROOT, directories)


class PlatformLayerOrderTests(unittest.TestCase):
    """Selected paths follow the `platform_layers` skill, lowest first."""

    def _path(self, relative):
        return dev.REPO_ROOT / relative

    def test_order_follows_the_skill_layers(self):
        paths = [
            self._path(relative)
            for relative in (
                "mcgowan",
                "components/logic/tests",
                "components/hal/tests/test-hal-stub",
                "components/utility/tests",
                "components/simulator/tests",
                "components/espidfcpp/tests",
                "components/simulator/exe/donny",
                dev.UNIT_TESTS_ESP32_DIR,
                dev.UNIT_TESTS_LINUX_DIR,
            )
        ]
        self.assertEqual(
            [
                dev._repo_relative(path)
                for path in dev._ordered_by_layer(paths)
            ],
            [
                "components/utility/tests",
                "components/hal/tests/test-hal-stub",
                "components/espidfcpp/tests",
                "components/logic/tests",
                "components/simulator/tests",
                "mcgowan",
                "components/simulator/exe/donny",
                dev.UNIT_TESTS_LINUX_DIR,
                dev.UNIT_TESTS_ESP32_DIR,
            ],
        )

    def test_hal_stub_is_ordered_before_hal_hwsim(self):
        stub = self._path("components/hal/hal_stub/board_stub.cpp")
        hwsim = self._path(
            "components/hal/hal_hwsim/src/wifi_driver_hwsim.cpp"
        )
        self.assertEqual(
            dev._ordered_by_layer([hwsim, stub]),
            [stub, hwsim],
        )

    def test_hwsim_backend_precedes_its_application(self):
        paths = [
            self._path("components/simulator/exe/wifi_hwsim"),
            self._path("components/hal/hal_hwsim"),
            self._path("components/hal/hal_stub"),
        ]
        self.assertEqual(
            [
                dev._repo_relative(path)
                for path in dev._ordered_by_layer(paths)
            ],
            [
                "components/hal/hal_stub",
                "components/hal/hal_hwsim",
                "components/simulator/exe/wifi_hwsim",
            ],
        )

    def test_a_tied_layer_keeps_the_input_order(self):
        tests = self._path("components/utility/tests/libutilitytestcases")
        source = tests / "CMakeLists.txt"
        self.assertEqual(
            dev._ordered_by_layer([source, tests]), [source, tests]
        )

    def test_unlayered_scopes_sort_before_the_stack(self):
        firmware = self._path("mcgowan")
        self.assertEqual(
            dev._ordered_by_layer([firmware, dev.REPO_ROOT]),
            [dev.REPO_ROOT, firmware],
        )

    def test_container_paths_use_the_same_order(self):
        paths = ["/project/mcgowan", "/project/components/utility"]
        self.assertEqual(
            dev._ordered_by_layer(paths),
            ["/project/components/utility", "/project/mcgowan"],
        )


class GccAnalyzerDriverTests(unittest.TestCase):
    """Pure command rewriting in `scripts/gcc_analyzer.py`."""

    def test_only_entries_with_the_analyzer_flag_are_selected(self):
        analyzed = {"command": "g++ -fanalyzer -o a.obj -c a.cpp"}
        ordinary = {"command": "gcc -o b.o -c b.c"}
        self.assertEqual(
            gcc_analyzer._analyzer_entries([analyzed, ordinary]),
            [analyzed],
        )

    def test_arguments_arrays_are_supported(self):
        entry = {
            "arguments": ["g++", "-fanalyzer", "-o", "a.obj", "-c",
                          "a.cpp"],
        }
        self.assertEqual(gcc_analyzer._analyzer_entries([entry]), [entry])

    def test_analysis_command_redirects_the_object_output_to_devnull(self):
        tokens = [
            "g++", "-Wall", "-fanalyzer", "-o", "a.obj", "-c", "a.cpp",
        ]
        self.assertEqual(
            gcc_analyzer._analysis_command(tokens),
            [
                "g++", "-Wall", "-fanalyzer", "-S", "-o", os.devnull,
                "a.cpp",
            ],
        )
        self.assertEqual(
            tokens,
            ["g++", "-Wall", "-fanalyzer", "-o", "a.obj", "-c", "a.cpp"],
        )

    def test_analysis_command_rejects_an_unexpected_command_shape(self):
        with self.assertRaises(ValueError):
            gcc_analyzer._analysis_command(["g++", "-c", "a.cpp"])


class ProjectDiscoveryTests(unittest.TestCase):
    """Projects and their targets are read from the tree, not a table."""

    # `$ENV{IDF_PATH}` contains braces, so substitute the name rather than
    # calling `str.format`.
    PROJECT_CMAKE = (
        "cmake_minimum_required(VERSION 3.22)\n"
        "include($ENV{IDF_PATH}/tools/cmake/project.cmake)\n"
        "project(NAME)\n"
    )

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()

    def _project(self, relative, name, target=None):
        directory = self.root / relative
        directory.mkdir(parents=True)
        (directory / "CMakeLists.txt").write_text(
            self.PROJECT_CMAKE.replace("NAME", name)
        )
        if target is not None:
            (directory / "sdkconfig.defaults").write_text(
                f'CONFIG_IDF_TARGET="{target}"\n'
            )
        return directory

    def _component(self, relative):
        directory = self.root / relative
        directory.mkdir(parents=True)
        (directory / "CMakeLists.txt").write_text(
            "idf_component_register()\n"
        )
        return directory

    def test_a_project_is_recognized_by_its_project_cmake_include(self):
        directory = self._project("mcgowan", "mcgowan", "esp32s3")
        component = self._component("mcgowan/main")
        self.assertEqual(
            dev._project_at(directory),
            dev.Project(directory, "mcgowan", "esp32s3"),
        )
        self.assertIsNone(dev._project_at(component))

    def test_a_project_without_defaults_builds_for_the_chip(self):
        directory = self._project("mcgowan", "mcgowan")
        self.assertEqual(dev._project_target(directory), dev.DEFAULT_TARGET)

    def test_committed_defaults_win_over_a_generated_sdkconfig(self):
        directory = self._project("tests/x", "x", "linux")
        (directory / "sdkconfig").write_text(
            'CONFIG_IDF_TARGET="esp32s3"\n'
        )
        self.assertEqual(dev._project_target(directory), "linux")

    def test_a_generated_sdkconfig_is_used_when_defaults_are_absent(self):
        directory = self._project("tests/x", "x")
        (directory / "sdkconfig").write_text(
            'CONFIG_IDF_TARGET="linux"\n'
        )
        self.assertEqual(dev._project_target(directory), "linux")

    def test_discovery_finds_nested_projects_and_stops_at_them(self):
        mcgowan = self._project("mcgowan", "mcgowan", "esp32s3")
        tests = self._project(
            "components/hal/tests/test-x", "test-x", "linux"
        )
        # This would look like a project, but it is inside one: discovery must
        # not descend into a project it has already found.
        (mcgowan / "main").mkdir()
        (mcgowan / "main" / "CMakeLists.txt").write_text(
            self.PROJECT_CMAKE.replace("NAME", "nested")
        )
        self.assertEqual(
            [
                project.directory
                for project in dev._discover_projects(self.root)
            ],
            [tests, mcgowan],
        )

    def test_build_output_and_vendored_trees_are_not_scanned(self):
        project = self._project(
            "components/tests/test-x", "test-x", "linux"
        )
        for pruned in (
            "build_root",
            "third_party/sml",
            "cmake-build-debug",
            dev.FW_ANALYZER_BUILD_DIR,
            dev.TEST_ANALYZER_BUILD_DIR,
        ):
            self._project(pruned, "hidden")
        self.assertEqual(
            [
                found.directory
                for found in dev._discover_projects(self.root)
            ],
            [project],
        )

    def test_a_host_test_is_a_linux_project_under_tests(self):
        suite = self._project(
            "components/hal/tests/test-x", "test-x", "linux"
        )
        app = self._project("components/hal/exe/app", "app", "linux")
        board = self._project(
            "components/hal/tests/board", "board", "esp32s3"
        )
        self.assertEqual(
            [
                project.directory
                for project in dev._host_test_projects_under(
                    self.root, root=self.root
                )
            ],
            [suite],
        )
        for project in (app, board):
            self.assertFalse(
                dev._is_host_test_project(
                    dev._project_at(project), root=self.root
                )
            )

    def test_an_on_target_test_is_a_chip_project_under_tests(self):
        board = self._project(
            "components/hal/tests/board", "board", "esp32s3"
        )
        self._project("components/hal/tests/host", "host", "linux")
        # The firmware is a chip project but is not a test.
        self._project("mcgowan", "mcgowan", "esp32s3")
        self.assertEqual(
            [
                project.directory
                for project in dev._on_target_test_projects_under(
                    self.root, root=self.root
                )
            ],
            [board],
        )

    def test_build_selection_is_every_project_under_each_directory(self):
        app = self._project("components/a/exe/app", "app", "linux")
        suite = self._project(
            "components/a/tests/test-a", "test-a", "linux"
        )
        other = self._project("mcgowan", "mcgowan", "esp32s3")
        self.assertEqual(
            dev._build_directories([self.root / "components"]),
            [app, suite],
        )
        self.assertEqual(
            dev._build_directories([self.root]),
            [app, suite, other],
        )

    def test_test_selection_is_the_host_suites_under_each_directory(self):
        suite = self._project(
            "components/a/tests/test-a", "test-a", "linux"
        )
        self._project("components/a/exe/app", "app", "linux")
        self._project("mcgowan", "mcgowan", "esp32s3")
        projects = dev._test_projects(
            [self.root / "components"], root=self.root
        )
        self.assertEqual([project.directory for project in projects], [suite])

    def test_a_directory_without_projects_is_rejected(self):
        empty = self.root / "empty"
        empty.mkdir()
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(dev._build_directories([empty]))
        self.assertIn("No ESP-IDF projects", err.getvalue())

    def test_a_directory_without_host_suites_is_rejected(self):
        self._project("components/a/exe/app", "app", "linux")
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(
                dev._test_projects(
                    [self.root / "components"], root=self.root
                )
            )
        self.assertIn("No host (`linux`) test projects", err.getvalue())

    def _escalate(self, directories):
        """The selection `build` starts from: any ESP-IDF project."""
        return dev._escalated_directories(
            directories, dev._espidf_projects_under, "ESP-IDF projects",
            root=self.root,
        )

    def test_a_directory_without_projects_climbs_to_its_parent(self):
        # The reported case: `build .` inside a component directory. The
        # component is not a project, so its parent (which holds one) runs.
        self._project(
            "components/logic/tests/standalone-test", "standalone-test",
            "linux"
        )
        component = self._component("components/logic/liblogic")
        err = io.StringIO()
        with redirect_stderr(err):
            selected = self._escalate([component])
        parent = self.root / "components" / "logic"
        self.assertEqual(selected, [parent])
        relative = dev._repo_relative(component, root=self.root)
        parent_relative = dev._repo_relative(parent, root=self.root)
        self.assertIn(
            f"No ESP-IDF projects in '{relative}'", err.getvalue()
        )
        self.assertIn(
            f"using its parent '{parent_relative}'", err.getvalue()
        )

    def test_the_climb_repeats_until_a_directory_has_projects(self):
        self._project("a", "a", "linux")
        deep = self.root / "a" / "b" / "c"
        deep.mkdir(parents=True)
        err = io.StringIO()
        with redirect_stderr(err):
            selected = self._escalate([deep])
        self.assertEqual(selected, [self.root / "a"])
        self.assertEqual(err.getvalue().count("using its parent"), 2)

    def test_a_directory_with_projects_is_used_as_given(self):
        project = self._project(
            "components/a/tests/test-a", "test-a", "linux"
        )
        err = io.StringIO()
        with redirect_stderr(err):
            selected = self._escalate([project])
        self.assertEqual(selected, [project])
        self.assertEqual(err.getvalue(), "")

    def test_the_climb_ends_at_the_repository_root(self):
        self._project("mcgowan", "mcgowan")
        deep = self.root / "components" / "logic" / "liblogic"
        deep.mkdir(parents=True)
        err = io.StringIO()
        with redirect_stderr(err):
            selected = self._escalate([deep])
        self.assertEqual(selected, [self.root])
        self.assertNotIn("bug in dev.py", err.getvalue())

    def test_a_root_without_the_projects_is_a_dev_py_bug(self):
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(self._escalate([self.root]))
        self.assertIn("bug in dev.py", err.getvalue())

    def test_directories_climbing_to_the_same_parent_run_once(self):
        self._project(
            "components/a/tests/test-a", "test-a", "linux"
        )
        first = self._component("components/a/libone")
        second = self._component("components/a/libtwo")
        with redirect_stderr(io.StringIO()):
            selected = self._escalate([first, second])
        self.assertEqual(selected, [self.root / "components" / "a"])


class FlashSelectionTests(unittest.TestCase):
    """`flash` and `monitor` select one built application from a tree."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()

    def _project(self, relative, name, target="esp32s3"):
        directory = self.root / relative
        directory.mkdir(parents=True)
        (directory / "CMakeLists.txt").write_text(
            ProjectDiscoveryTests.PROJECT_CMAKE.replace("NAME", name)
        )
        if target is not None:
            (directory / "sdkconfig.defaults").write_text(
                f'CONFIG_IDF_TARGET="{target}"\n'
            )
        return directory

    def _build_tree(
        self,
        relative,
        name,
        build=dev.FW_BUILD_DIR,
        target="esp32s3",
        elf=True,
        metadata=True,
    ):
        project = self._project(relative, name, target)
        build_dir = project / build
        build_dir.mkdir(parents=True)
        if metadata:
            (build_dir / "project_description.json").write_text(
                json.dumps({"project_name": name, "target": target})
            )
        if elf:
            (build_dir / f"{name}.elf").write_text("")
        return build_dir

    def test_one_build_tree_is_selected_with_its_binary(self):
        build = self._build_tree("mcgowan", "mcgowan")
        selected = dev._flash_selection(self.root, root=self.root)
        self.assertEqual(selected.project, self.root / "mcgowan")
        self.assertEqual(selected.build_directory, build)
        self.assertEqual(selected.target, "esp32s3")
        self.assertEqual(selected.elf, build / "mcgowan.elf")

    def test_a_build_tree_is_recognized_by_metadata_not_its_name(self):
        build = self._build_tree("mcgowan", "mcgowan", build="out")
        self.assertEqual(
            dev._flash_selection(self.root, root=self.root).build_directory,
            build,
        )

    def test_a_linux_build_is_not_flashable(self):
        self._build_tree(
            "unit-tests/unit-tests-linux", "unit-tests-linux", target="linux"
        )
        with redirect_stderr(io.StringIO()):
            self.assertIsNone(dev._flash_selection(self.root, root=self.root))

    def test_an_analyzer_tree_is_ignored(self):
        project = self._project("mcgowan", "mcgowan")
        analyzer = project / dev.FW_ANALYZER_BUILD_DIR
        analyzer.mkdir()
        (analyzer / "project_description.json").write_text(
            json.dumps({"project_name": "mcgowan", "target": "esp32s3"})
        )
        # The analyzer never links this, but even a stray ELF must not make
        # the tree flashable.
        (analyzer / "mcgowan.elf").write_text("")
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(dev._flash_selection(analyzer, root=self.root))
        self.assertIn("has no ESP32 build tree", err.getvalue())
        self.assertIn("mcgowan", err.getvalue())

    def test_a_build_tree_without_its_app_elf_is_ignored(self):
        self._build_tree("mcgowan", "mcgowan", elf=False)
        with redirect_stderr(io.StringIO()):
            self.assertIsNone(dev._flash_selection(self.root, root=self.root))

    def test_the_bootloader_elf_is_not_an_application(self):
        build = self._build_tree("mcgowan", "mcgowan", elf=False)
        (build / "bootloader").mkdir()
        (build / "bootloader" / "bootloader.elf").write_text("")
        with redirect_stderr(io.StringIO()):
            self.assertIsNone(dev._flash_selection(self.root, root=self.root))

    def test_a_malformed_project_description_is_ignored(self):
        build = self._build_tree("mcgowan", "mcgowan")
        (build / "project_description.json").write_text("{not json")
        with redirect_stderr(io.StringIO()):
            self.assertIsNone(dev._flash_selection(self.root, root=self.root))

    def test_an_ancestor_finds_a_build_tree_below_it(self):
        build = self._build_tree(
            "components/hal/tests/board", "board"
        )
        selected = dev._flash_selection(
            self.root / "components", root=self.root
        )
        self.assertEqual(selected.build_directory, build)

    def test_a_subdirectory_climbs_to_its_projects_build(self):
        build = self._build_tree("mcgowan", "mcgowan")
        (self.root / "mcgowan" / "src").mkdir()
        err = io.StringIO()
        with redirect_stderr(err):
            selected = dev._flash_selection(
                self.root / "mcgowan" / "src", root=self.root
            )
        self.assertEqual(selected.build_directory, build)
        self.assertIn("using its parent", err.getvalue())

    def test_an_unbuilt_project_does_not_fall_through_to_a_sibling(self):
        unbuilt = self._project(
            "unit-tests/unit-tests-esp32", "unit-tests-esp32"
        )
        (unbuilt / "main").mkdir()
        self._build_tree("mcgowan", "mcgowan")
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(
                dev._flash_selection(unbuilt / "main", root=self.root)
            )
        self.assertIn("has no ESP32 build tree", err.getvalue())
        self.assertIn("unit-tests/unit-tests-esp32", err.getvalue())

    def test_several_build_trees_are_listed_and_none_is_selected(self):
        first = self._build_tree("mcgowan", "mcgowan")
        second = self._build_tree(
            "unit-tests/unit-tests-esp32", "unit-tests-esp32"
        )
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(
                dev._flash_selection(self.root, root=self.root)
            )
        message = err.getvalue()
        self.assertIn("More than one", message)
        self.assertIn(dev._repo_relative(first, root=self.root), message)
        self.assertIn(dev._repo_relative(second, root=self.root), message)

    def test_no_build_tree_anywhere_is_an_error(self):
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(
                dev._flash_selection(self.root, root=self.root)
            )
        self.assertIn("No ESP32 binary", err.getvalue())

    def test_vendored_and_clion_build_trees_are_not_searched(self):
        for relative in (
            "third_party/sml",
            "cmake-build-debug",
            ".git/checkout",
        ):
            self._build_tree(relative, "hidden")
        with redirect_stderr(io.StringIO()):
            self.assertIsNone(
                dev._flash_selection(self.root, root=self.root)
            )


class FlashCommandTests(unittest.TestCase):
    """`flash` and `monitor` run the selected build tree in the container."""

    def _selected(self):
        return dev.FlashBinary(
            dev.REPO_ROOT / "mcgowan",
            dev.REPO_ROOT / "mcgowan" / "build_esp32s3",
            "esp32s3",
            dev.REPO_ROOT / "mcgowan" / "build_esp32s3" / "mcgowan.elf",
        )

    def test_the_current_directory_is_the_default(self):
        with (
            mock.patch.object(
                dev, "_start_directories", return_value=[dev.REPO_ROOT]
            ) as start,
            mock.patch.object(
                dev, "_flash_selection", return_value="selected"
            ) as select,
        ):
            self.assertEqual(dev._flash_command_selection(None), "selected")
        start.assert_called_once_with([])
        select.assert_called_once_with(dev.REPO_ROOT)

    def test_a_named_directory_is_searched(self):
        components = dev.REPO_ROOT / "components"
        with (
            mock.patch.object(
                dev, "_start_directories", return_value=[components]
            ) as start,
            mock.patch.object(
                dev, "_flash_selection", return_value="selected"
            ) as select,
        ):
            self.assertEqual(
                dev._flash_command_selection("components"), "selected"
            )
        start.assert_called_once_with(["components"])
        select.assert_called_once_with(components)

    def test_a_rejected_directory_selects_nothing(self):
        with mock.patch.object(dev, "_start_directories", return_value=None):
            self.assertIsNone(dev._flash_command_selection("bogus"))

    def test_the_chosen_build_tree_travels_to_the_container(self):
        with (
            mock.patch.object(
                dev, "_flash_command_selection", return_value=self._selected()
            ),
            mock.patch.object(dev, "change_to_container") as hop,
        ):
            selected = dev._enter_flash_command("flash", "mcgowan")
        self.assertEqual(selected, self._selected())
        hop.assert_called_once_with(
            ["flash", "/project/mcgowan/build_esp32s3"]
        )

    def test_flash_runs_the_selected_tree_then_monitor(self):
        with (
            mock.patch.object(
                dev, "_flash_command_selection", return_value=self._selected()
            ),
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(dev, "run", return_value=0) as run,
            mock.patch.object(dev, "_configured_port", return_value=None),
            redirect_stdout(io.StringIO()),
        ):
            self.assertEqual(dev.cmd_flash("mcgowan"), 0)
        run.assert_called_once_with(
            dev._idf("mcgowan", "build_esp32s3", "flash", "monitor")
        )

    def test_monitor_runs_the_selected_tree_without_flashing(self):
        with (
            mock.patch.object(
                dev, "_flash_command_selection", return_value=self._selected()
            ),
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(dev, "run", return_value=0) as run,
            mock.patch.object(dev, "_configured_port", return_value=None),
            redirect_stdout(io.StringIO()),
        ):
            self.assertEqual(dev.cmd_monitor("mcgowan"), 0)
        run.assert_called_once_with(
            dev._idf("mcgowan", "build_esp32s3", "monitor")
        )

    def test_the_configured_port_is_passed_through(self):
        with (
            mock.patch.object(
                dev, "_flash_command_selection", return_value=self._selected()
            ),
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(dev, "run", return_value=0) as run,
            mock.patch.object(
                dev, "_configured_port", return_value="/dev/ttyUSB0"
            ),
            redirect_stdout(io.StringIO()),
        ):
            self.assertEqual(dev.cmd_flash("mcgowan"), 0)
        run.assert_called_once_with(
            dev._idf(
                "mcgowan", "build_esp32s3", "flash", "monitor",
                port="/dev/ttyUSB0",
            )
        )

    def test_no_selection_does_not_hop_or_run(self):
        with (
            mock.patch.object(
                dev, "_flash_command_selection", return_value=None
            ),
            mock.patch.object(dev, "change_to_container") as hop,
            mock.patch.object(dev, "run") as run,
        ):
            self.assertEqual(dev.cmd_flash(), 1)
            self.assertEqual(dev.cmd_monitor(), 1)
        hop.assert_not_called()
        run.assert_not_called()

    def test_a_failed_flash_prints_the_serial_hint(self):
        err = io.StringIO()
        with (
            mock.patch.object(
                dev, "_flash_command_selection", return_value=self._selected()
            ),
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(dev, "run", return_value=1),
            mock.patch.object(
                dev, "_serial_conflict_hint", return_value="use another port"
            ),
            mock.patch.object(dev, "_configured_port", return_value=None),
            redirect_stdout(io.StringIO()),
            redirect_stderr(err),
        ):
            self.assertEqual(dev.cmd_flash("mcgowan"), 1)
        self.assertIn("use another port", err.getvalue())

    def test_both_commands_take_an_optional_directory(self):
        parser = dev._build_parser()
        for command in ("flash", "monitor"):
            with self.subTest(command=command):
                self.assertEqual(
                    parser.parse_args([command, "mcgowan"]).directory,
                    "mcgowan",
                )
                self.assertIsNone(parser.parse_args([command]).directory)

    def test_the_handlers_receive_the_directory(self):
        for command in ("flash", "monitor"):
            with self.subTest(command=command):
                args = mock.Mock(command=command, directory="mcgowan")
                args.handler.return_value = 3
                self.assertEqual(dev._dispatch(args), 3)
                args.handler.assert_called_once_with("mcgowan")


class OutsideRepositoryTests(unittest.TestCase):
    """A directory outside the repository is always rejected.

    This covers both an explicit argument (`.` or an absolute path) and the
    implicit start directory: `cd ~ && dev.py build` must not silently build
    the repository, just as `cd ~ && dev.py build .` must not try to build
    the home directory.
    """

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.outside = Path(tmp.name).resolve()

    def test_a_relative_argument_outside_the_repository_is_rejected(self):
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(
                dev._parse_directories(["."], cwd=self.outside)
            )
        self.assertIn("outside", err.getvalue())

    def test_an_absolute_argument_outside_the_repository_is_rejected(self):
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(
                dev._parse_directories([str(self.outside)])
            )
        self.assertIn("outside", err.getvalue())

    def test_build_rejects_a_system_directory(self):
        # The concrete case: `dev.py build /etc` must not build anything.
        self.assertTrue(Path("/etc").is_dir())
        with (
            mock.patch.object(dev, "change_to_container") as hop,
            mock.patch.object(dev, "run") as run,
            redirect_stderr(io.StringIO()),
        ):
            self.assertEqual(dev.cmd_build(["/etc"]), 1)
        hop.assert_not_called()
        run.assert_not_called()

    def test_the_default_start_directory_outside_is_rejected(self):
        err = io.StringIO()
        with (
            mock.patch.object(Path, "cwd", return_value=self.outside),
            redirect_stderr(err),
        ):
            self.assertIsNone(dev._start_directories([]))
        self.assertIn("outside", err.getvalue())

    def test_commands_fail_before_the_container_hop(self):
        calls = []
        hops = []
        original_run = dev.run
        original_hop = dev.change_to_container
        try:
            dev.run = lambda cmd, cwd=dev.REPO_ROOT: calls.append(cmd) or 0
            dev.change_to_container = (
                lambda trailing=None: hops.append(trailing)
            )
            for handler in (
                lambda: dev.cmd_build([]),
                lambda: dev.cmd_test_linux([]),
                lambda: dev.cmd_test_esp32([]),
                lambda: dev.cmd_format([]),
                lambda: dev.cmd_format_check([]),
                lambda: dev.cmd_format_check_staged([]),
            ):
                with (
                    self.subTest(handler=handler),
                    mock.patch.object(
                        Path, "cwd", return_value=self.outside
                    ),
                    redirect_stderr(io.StringIO()),
                ):
                    self.assertEqual(handler(), 1)
        finally:
            dev.run = original_run
            dev.change_to_container = original_hop
        self.assertEqual(calls, [])
        self.assertEqual(hops, [])

    def test_tidy_rejects_an_outside_start_directory(self):
        err = io.StringIO()
        with (
            mock.patch.object(Path, "cwd", return_value=self.outside),
            redirect_stderr(err),
        ):
            self.assertIsNone(dev._parse_tidy_scopes([]))
        self.assertIn("outside", err.getvalue())

    def test_tidy_starts_from_a_subdirectory(self):
        components = dev.REPO_ROOT / "components"
        with mock.patch.object(
            dev, "_start_directory", return_value=components
        ):
            self.assertEqual(dev._parse_tidy_scopes([]), [components])


class SubmoduleTests(unittest.TestCase):
    """The vendored `sml` submodule and the commands that fetch and skip it.

    `third_party/sml` is a git submodule pinned to boost-ext/sml v1.2.0 and a
    requirement of the `liblogic` component. A bare clone leaves it empty, so
    `build`/`test`/`clang-tidy` fetch it and CI runs `submodules` on its own.
    Its sources are vendored: never formatted, never analyzed.
    """

    SML_PATH = "third_party/sml"
    SML_URL = "https://github.com/boost-ext/sml.git"
    # The commit tag v1.2.0 points at; the gitlink must record exactly this.
    SML_COMMIT = "2d8485da6661519a7697b5f800c7165c543fa499"

    def test_sml_is_a_registered_submodule(self):
        self.assertIn(self.SML_PATH, dev.SUBMODULES)

    def test_every_submodule_has_a_marker_inside_it(self):
        for submodule in dev.SUBMODULES:
            with self.subTest(submodule=submodule):
                marker = dev.SUBMODULE_MARKERS[submodule]
                self.assertTrue(
                    marker.startswith(submodule + "/"),
                    f"marker {marker!r} is outside {submodule}",
                )

    def test_gitmodules_records_the_submodule_url(self):
        gitmodules = (dev.REPO_ROOT / ".gitmodules").read_text()
        self.assertIn(f"path = {self.SML_PATH}", gitmodules)
        self.assertIn(f"url = {self.SML_URL}", gitmodules)

    def test_sml_is_pinned_to_the_v1_2_0_commit(self):
        # A gitlink (mode 160000) records the exact commit, so the pin is a tag
        # that resolves to one commit rather than a branch that moves. Read the
        # index (`ls-files -s`), which is what a commit records and which is
        # already correct before the submodule is committed.
        entry = subprocess.run(
            ("git", "ls-files", "-s", "--", self.SML_PATH),
            cwd=dev.REPO_ROOT,
            capture_output=True,
            text=True,
            check=True,
        ).stdout.split()
        self.assertEqual(entry[0], "160000", entry)
        self.assertEqual(entry[1], self.SML_COMMIT, entry)

    def test_missing_submodules_reports_an_unfetched_tree(self):
        # A bare clone has the gitlink but no marker file, so the fetch path
        # must fire; with the marker present it must not.
        markers = {self.SML_PATH: f"{self.SML_PATH}/include/boost/sml.hpp"}
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self.assertEqual(
                dev._missing_submodules(markers, root=root), [self.SML_PATH]
            )
            marker = root / markers[self.SML_PATH]
            marker.parent.mkdir(parents=True)
            marker.write_text("// sml\n")
            self.assertEqual(dev._missing_submodules(markers, root=root), [])

    def test_update_command_init_recurses_over_the_named_paths(self):
        self.assertEqual(
            dev._submodule_update_command([self.SML_PATH]),
            [
                "git", "submodule", "update", "--init", "--recursive", "--",
                self.SML_PATH,
            ],
        )

    def test_submodules_command_is_registered_and_documented(self):
        self.assertIn("submodules", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["submodules"], dev.cmd_submodules)
        self.assertTrue((dev.cmd_submodules.__doc__ or "").strip())

    def _function_body(self, name):
        source = (dev.REPO_ROOT / "scripts" / "dev.py").read_text()
        return source.split(f"def {name}", 1)[1].split("\ndef ", 1)[0]

    def test_commands_fetch_missing_submodules(self):
        # A fresh clone must build/test/lint without a manual submodule step,
        # so each entry point checks first.
        for name in (
            "cmd_build",
            "_run_suites",
            "cmd_clang_tidy",
        ):
            with self.subTest(function=name):
                self.assertIn(
                    "_ensure_submodules()", self._function_body(name)
                )

    def test_submodules_command_does_not_hop_into_a_container(self):
        # `git submodule update` runs on whichever side invoked dev.py, so the
        # vendored sources land in the real working tree either way.
        self.assertIn(
            "change_to_container()", self._function_body("cmd_submodules")
        )

    def test_ci_fetches_submodules_before_building(self):
        workflow = (
            dev.REPO_ROOT / ".github" / "workflows" / "ci.yml"
        ).read_text()
        fetch = workflow.index("python3 ./scripts/dev.py submodules")
        build = workflow.index("python3 ./scripts/dev.py build")
        self.assertLess(fetch, build)

    def test_vendored_sources_are_never_analyzed_or_formatted(self):
        # clang-tidy is seeded from the compile database (not ROOTS), so it
        # needs an explicit guard; clang-format discovers files under ROOTS,
        # and `third_party/` is not one of them.
        self.assertTrue(
            dev._is_vendored(Path(f"{self.SML_PATH}/include/boost/sml.hpp"))
        )
        self.assertFalse(
            dev._is_vendored(Path("components/sml/CMakeLists.txt"))
        )
        self.assertFalse(
            dev._is_vendored(
                Path("components/logic/liblogic/include/logic/mode.hpp")
            )
        )
        self.assertNotIn("third_party", dev.ROOTS)

    def test_component_wraps_the_submodule_headers(self):
        # ESP-IDF needs a component with `idf_component_register`; the upstream
        # tree must never be one, so a thin wrapper points at its headers and
        # `liblogic` requires that wrapper.
        wrapper = (
            dev.REPO_ROOT / "components" / "sml" / "CMakeLists.txt"
        ).read_text()
        self.assertIn("idf_component_register", wrapper)
        self.assertIn(f"{self.SML_PATH}/include", wrapper)
        logic = (
            dev.REPO_ROOT / "components" / "logic" / "liblogic"
            / "CMakeLists.txt"
        ).read_text()
        self.assertIn("sml", logic.split("REQUIRES", 1)[1])


class IdfRunnerTests(unittest.TestCase):
    """The aggregate targets reach `idf.py` through `scripts/idf.sh`.

    The image's entrypoint sources `export.sh`, but nothing started *later*
    (CLion's CMake/Ninja build in particular) inherits that environment, so a
    bare `idf.py` there dies with "TypeError: ... got 'NoneType'" because
    `ESP_IDF_VERSION` is unset. The CMake targets must therefore go through the
    wrapper, which establishes the environment itself; see scripts/idf.sh.
    """

    RUNNER = "scripts/idf.sh"

    def _runner(self) -> Path:
        return dev.REPO_ROOT / self.RUNNER

    def test_runner_exists_and_is_executable(self):
        runner = self._runner()
        self.assertTrue(runner.is_file(), f"missing {runner}")
        self.assertTrue(
            os.access(runner, os.X_OK),
            f"runner is not executable: {runner}",
        )

    def test_runner_is_tracked_by_git(self):
        tracked = subprocess.run(
            ("git", "ls-files", "--", self.RUNNER),
            cwd=dev.REPO_ROOT,
            capture_output=True,
            text=True,
            check=True,
        ).stdout.splitlines()
        self.assertIn(self.RUNNER, tracked)

    def test_runner_establishes_the_environment_when_absent(self):
        script = self._runner().read_text()
        # idf.py needs both of these; export.sh is what provides them.
        self.assertIn("IDF_PYTHON_ENV_PATH", script)
        self.assertIn("ESP_IDF_VERSION", script)
        self.assertIn("export.sh", script)
        # ...and it must fail loudly rather than exec into a broken env.
        self.assertIn("exit 1", script)

    def test_runner_passes_the_command_through_unmodified(self):
        script = self._runner().read_text()
        self.assertIn('exec "$@"', script)

    def test_aggregate_targets_use_the_runner(self):
        # Every `<subproject>_build` target runs idf.py via the wrapper, never
        # the bare binary: that is what makes an IDE-launched build work.
        root_cmake = (dev.REPO_ROOT / "CMakeLists.txt").read_text()
        self.assertIn("set(IDF_RUNNER", root_cmake)
        self.assertIn('"${IDF_RUNNER}"', root_cmake)
        # The runner is referenced from the shared helper, so no target can
        # accidentally bypass it.
        helper = root_cmake.split("function(_idf_subproject", 1)[1]
        self.assertIn('"${IDF_RUNNER}"', helper.split("endfunction()", 1)[0])

    def test_set_target_is_skipped_for_a_configured_tree(self):
        # The helper reads the tree's cache and drops any `set-target` step
        # that asks for the target it already records, so a repeat build does
        # not wipe ninja's dependency log.
        root_cmake = (dev.REPO_ROOT / "CMakeLists.txt").read_text()
        helper = root_cmake.split("function(_idf_subproject", 1)[1]
        helper = helper.split("endfunction()", 1)[0]
        self.assertIn('REGEX "^IDF_TARGET:"', helper)
        self.assertIn("requested_target STREQUAL configured_target", helper)
        self.assertIn("continue()", helper)


class ClionRunConfigurationTests(unittest.TestCase):
    """The generated CLion CMake run configurations are internally valid.

    Validate the generator output rather than the working-tree files: `.idea`
    is generated and git-ignored, and CLion rewrites it as it edits. A CMake
    run configuration is bound to one CMake project by `PROJECT_NAME`, which
    must be the name the root `project()` declares, and its `CONFIG_NAME`
    must name a generated profile, otherwise CLion reports "cannot find any
    profile" / no target.
    """

    def _root_project_name(self) -> str:
        """The single `project()` name declared by the root CMakeLists.txt."""
        root_cmake = (dev.REPO_ROOT / "CMakeLists.txt").read_text()
        names = re.findall(r"^project\(\s*([A-Za-z0-9_]+)", root_cmake, re.M)
        self.assertEqual(
            len(names), 1, f"root CMakeLists.txt declares project() {names}"
        )
        return names[0]

    def _generated_configs(self) -> dict[str, str]:
        configs = dev._clion_run_config_map(dev.REPO_ROOT)
        self.assertTrue(configs, "no run configurations generated")
        return configs

    def _cmake_run_configurations(self):
        """(filename, element) for every native CMake run configuration."""
        import xml.etree.ElementTree as ET

        found = []
        for filename, content in sorted(self._generated_configs().items()):
            root = ET.fromstring(content)
            for configuration in root.iter("configuration"):
                if configuration.get("type") == "CMakeRunConfiguration":
                    found.append((filename, configuration))
        self.assertTrue(found, "no CMake run configurations generated")
        return found

    def test_every_cmake_run_configuration_names_the_root_project(self):
        expected = self._root_project_name()
        for name, configuration in self._cmake_run_configurations():
            with self.subTest(configuration=name):
                self.assertEqual(configuration.get("PROJECT_NAME"), expected)

    def test_cmake_run_configurations_name_an_existing_profile(self):
        # CONFIG_NAME selects the profile that supplies the build directory and
        # toolchain, so a name that is not in the generated cmake.xml fails.
        cmake_xml = dev._render_clion_cmake_xml(
            dev._clion_linux_descriptors(dev.REPO_ROOT)
        )
        profiles = set(re.findall(r'PROFILE_NAME="([^"]+)"', cmake_xml))
        self.assertTrue(profiles, ".idea/cmake.xml declares no profiles")
        for name, configuration in self._cmake_run_configurations():
            with self.subTest(configuration=name):
                self.assertIn(configuration.get("CONFIG_NAME"), profiles)

    def _root_targets(self) -> set[str]:
        """Targets the root aggregator defines.

        A CMake run configuration resolves TARGET_NAME against the project in
        PROJECT_NAME, which is the root aggregator - not against the
        subproject whose sources are being built. The root declares one
        `add_custom_target(<sub>_build)` per subproject (via
        `_idf_subproject`) and nothing else, so those `*_build` names are the
        only ones resolvable from a run configuration.
        """
        root_cmake = (dev.REPO_ROOT / "CMakeLists.txt").read_text()
        # `add_custom_target(${sub}_build ALL ...)` is the one target
        # statement.
        self.assertIn("add_custom_target(${name}_build", root_cmake)
        # The concrete names come from the `_idf_subproject(<name> ...)` calls.
        return {
            f"{sub}_build"
            for sub in re.findall(
                r"^\s*_idf_subproject\(\s*([A-Za-z0-9_-]+)", root_cmake, re.M
            )
        }

    def test_every_linux_executable_has_run_test_and_debug_configurations(
        self,
    ):
        # Each linux subproject builds one ELF. A run configuration names it
        # through RUN_PATH (CLion's executable field) because the root CMake
        # project has no executable targets - only `*_build` UTILITY wrappers
        # that call idf.py. Each executable gets a run/test config plus an
        # identical debug sibling, so Debug is discoverable in the dropdown.
        elf_configs = [
            (name, config)
            for name, config in self._cmake_run_configurations()
            if (config.get("RUN_PATH") or "").endswith(".elf")
        ]
        # Privileged projects are built but never launched by CLion, so they
        # deliberately have no run configuration.
        projects = [
            project
            for project in dev._discover_projects(dev.REPO_ROOT)
            if project.target == "linux"
            and dev._repo_relative(project.directory)
            not in dev.PRIVILEGED_LINUX_PROJECTS
        ]
        self.assertTrue(projects, "no linux projects discovered")
        descriptors = dev._clion_linux_descriptors(dev.REPO_ROOT)
        self.assertEqual(len(elf_configs), 2 * len(descriptors))
        expected_names = set()
        for descriptor in descriptors:
            verb = "run" if descriptor["kind"] == "app" else "test"
            expected_names.add(f'{verb}: {descriptor["aggregate_id"]}')
            expected_names.add(f'debug: {descriptor["aggregate_id"]}')
        self.assertEqual(
            {config.get("name") for _, config in elf_configs},
            expected_names,
        )
        configured = set()
        for name, config in elf_configs:
            with self.subTest(configuration=name):
                run_path = config.get("RUN_PATH")
                self.assertTrue(run_path.startswith("$PROJECT_DIR$/"))
                relative = run_path[len("$PROJECT_DIR$/"):]
                directory, executable = relative.rsplit("/", 1)
                self.assertTrue(executable.endswith(".elf"))
                self.assertTrue(directory.endswith("/build_linux"))
                project_dir = directory.rsplit("/build_linux", 1)[0]
                configured.add(project_dir)
                build = config.find(
                    "./method/option[@name='com.jetbrains.cidr.execution."
                    "CidrBuildBeforeRunTaskProvider$BuildBeforeRunTask']"
                )
                self.assertIsNotNone(build, f"{name}: no before-launch build")
                self.assertEqual(build.get("enabled"), "true")
        expected = {
            dev._repo_relative(project.directory) for project in projects
        }
        self.assertEqual(configured, expected)

    def test_generates_one_native_build_configuration_per_project(self):
        builds = [
            name
            for name, config in self._cmake_run_configurations()
            if name.startswith("build__")
        ]
        self.assertEqual(
            set(builds),
            {
                "build__mcgowan__container_.xml",
                "build__donny__container_.xml",
                "build__test-hal-stub__container_.xml",
                "build__test-esp_timer-stub__container_.xml",
                "build__esp-idf-stability__container_.xml",
                "build__unit-tests-linux__container_.xml",
            },
        )
        self.assertEqual(len(builds), 6)

    def test_only_elf_configurations_carry_a_run_path(self):
        for name, configuration in self._cmake_run_configurations():
            with self.subTest(configuration=name):
                run_path = configuration.get("RUN_PATH")
                if configuration.get("name", "").startswith("build: "):
                    self.assertIsNone(run_path)
                else:
                    self.assertTrue((run_path or "").endswith(".elf"))

    def test_cmake_run_configurations_name_an_existing_root_target(self):
        # Regression: the configurations used to name the subprojects' ESP-IDF
        # ELF targets (mcgowan.elf, donny.elf, ...). Those belong to the
        # subprojects' own CMake projects, so they are invisible from the root
        # aggregator that PROJECT_NAME binds to, and CLion fails with
        # "cannot find target" instead of building.
        root = self._root_targets()
        self.assertTrue(root, "root CMakeLists.txt defines no *_build targets")
        for name, configuration in self._cmake_run_configurations():
            with self.subTest(configuration=name):
                project_name = configuration.get("PROJECT_NAME")
                self.assertIn(
                    configuration.get("TARGET_NAME"),
                    root,
                    f"{name}: TARGET_NAME "
                    f"{configuration.get('TARGET_NAME')!r} is not a target of "
                    f"{project_name!r} (has {sorted(root)})",
                )


class ClionExclusionTests(unittest.TestCase):
    """CLion's generated module excludes every generated and vendored tree.

    CLion does not honour .gitignore for project analysis, so build output
    and vendored trees have to be marked excluded in the generated `.iml`.
    Validate the generator instead of reading the working-tree file: a
    running CLion can rewrite the file, and it is no longer tracked. Derive
    the expected list from the same sources that create those trees:
    `dev._discover_projects` for the subproject build directories, the
    generated `cmake.xml` for CLion's own trees, and the fixed set of
    documentation/container/vendored directories. A new subproject or
    profile that misses an exclusion then fails self-check.
    """

    def _cmake_xml(self) -> str:
        return dev._render_clion_cmake_xml(
            dev._clion_linux_descriptors(dev.REPO_ROOT)
        )

    def _excluded_directories(self) -> set[str]:
        import xml.etree.ElementTree as ET

        content = dev._render_clion_module(
            dev._clion_excluded_directories(
                dev.REPO_ROOT, self._cmake_xml()
            )
        )
        root = ET.fromstring(content)
        prefix = "file://$MODULE_DIR$/"
        excluded = set()
        for folder in root.iter("excludeFolder"):
            url = folder.get("url") or ""
            self.assertTrue(
                url.startswith(prefix),
                f"unexpected excludeFolder URL {url!r}",
            )
            excluded.add(url[len(prefix):])
        return excluded

    def test_excludes_every_subproject_build_directory(self) -> None:
        excluded = self._excluded_directories()
        projects = dev._discover_projects(dev.REPO_ROOT)
        self.assertTrue(projects, "no subprojects discovered")
        for project in projects:
            relative = project.directory.relative_to(dev.REPO_ROOT).as_posix()
            build_dir = (
                dev.TEST_BUILD_DIR
                if project.target == "linux"
                else dev.FW_BUILD_DIR
            )
            with self.subTest(project=relative):
                self.assertIn(f"{relative}/{build_dir}", excluded)

    def test_excludes_every_clion_generation_directory(self) -> None:
        import xml.etree.ElementTree as ET

        excluded = self._excluded_directories()
        prefix = "$PROJECT_DIR$/"
        found = 0
        configurations = ET.fromstring(self._cmake_xml()).iter("configuration")
        for configuration in configurations:
            generation_dir = configuration.get("GENERATION_DIR") or ""
            if not generation_dir:
                continue
            self.assertTrue(
                generation_dir.startswith(prefix),
                f"unexpected GENERATION_DIR {generation_dir!r}",
            )
            found += 1
            with self.subTest(profile=configuration.get("PROFILE_NAME")):
                self.assertIn(generation_dir[len(prefix):], excluded)
        self.assertTrue(found, "no CMake generation directories found")

    def test_excludes_every_analyzer_build_directory(self) -> None:
        excluded = self._excluded_directories()
        projects = dev._discover_projects(dev.REPO_ROOT)
        self.assertTrue(projects, "no subprojects discovered")
        for project in projects:
            relative = project.directory.relative_to(dev.REPO_ROOT).as_posix()
            analyzer = dev._analyzer_build_dir(project.target)
            with self.subTest(project=relative):
                self.assertIn(f"{relative}/{analyzer}", excluded)

    def test_excludes_root_build_and_non_source_trees(self) -> None:
        excluded = self._excluded_directories()
        for directory in (
            dev.ROOT_BUILD_DIR,
            "doc",
            "docker",
            "third_party",
            dev.CLION_DB_DIRECTORY,
        ):
            with self.subTest(directory=directory):
                self.assertIn(directory, excluded)

    def test_drops_dead_exclusion_paths(self) -> None:
        excluded = self._excluded_directories()
        for stale in (
            "donny/cmake-build-linux-donny",
            "espidf-cpp-test/cmake-build-linux-espidf-cpp-test",
            "test/cmake-build-linux-test",
        ):
            with self.subTest(path=stale):
                self.assertNotIn(stale, excluded)

    def test_module_output_is_stable_and_self_describing(self) -> None:
        exclusions = dev._clion_excluded_directories(
            dev.REPO_ROOT, self._cmake_xml()
        )
        first = dev._render_clion_module(exclusions)
        second = dev._render_clion_module(list(reversed(exclusions)))
        self.assertEqual(first, second)
        self.assertEqual(exclusions, sorted(set(exclusions)))
        self.assertIn(
            "Generated by scripts/dev.py clion-run-configs", first
        )
        self.assertTrue(first.endswith("\n"))

    def test_modules_xml_references_the_generated_module(self) -> None:
        content = (dev.REPO_ROOT / ".idea" / "modules.xml").read_text()
        self.assertIn(f"$PROJECT_DIR$/{dev.CLION_MODULE_FILE}", content)


class DevImageTests(unittest.TestCase):
    """The pinned prebuilt image is wired up consistently.

    The dev image is pulled, not built: `docker-compose.yml`, `dev.py`
    (`DEV_IMAGE`) and CI must all name the same tag, or CI would run a
    different toolchain than a developer does.
    """

    def test_dev_image_is_the_pinned_prebuilt_tag(self):
        self.assertEqual(dev.DEV_IMAGE, "marcpawl/esp-idf:20261207")

    def test_compose_pins_the_same_image(self):
        compose = (dev.REPO_ROOT / "docker" / "docker-compose.yml").read_text()
        self.assertIn(f"image: {dev.DEV_IMAGE}", compose)

    def test_compose_pulls_instead_of_rebuilding(self):
        # `pull_policy: missing` fetches the pinned image from the registry; a
        # `build:` section alone would let compose rebuild it silently.
        compose = (dev.REPO_ROOT / "docker" / "docker-compose.yml").read_text()
        self.assertIn("pull_policy: missing", compose)

    def test_ci_pulls_the_image_and_does_not_build_it(self):
        ci = (dev.REPO_ROOT / ".github" / "workflows" / "ci.yml").read_text()
        self.assertIn("dev.py pull", ci)
        # Building the image in CI would defeat the pinned prebuilt image.
        self.assertNotIn("dev.py image", ci)
        self.assertNotIn("setup-buildx-action", ci)

    def test_dockerfile_is_kept_so_the_image_can_be_rebuilt(self):
        # The image is prebuilt, but the Dockerfile stays reproducible.
        self.assertTrue((dev.REPO_ROOT / "docker" / "Dockerfile").is_file())
        compose = (dev.REPO_ROOT / "docker" / "docker-compose.yml").read_text()
        self.assertIn("dockerfile: Dockerfile", compose)

    def test_pull_is_registered_and_host_only(self):
        self.assertIn("pull", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["pull"], dev.cmd_pull)

    def test_dev_image_tag_is_date_stamped(self):
        # Published tags are date-stamped and never moved, so a rebuild is
        # always published under a new tag rather than overwriting a pinned
        # one that CI and every developer already reference. A second publish
        # on the same day takes a letter suffix (20261109 -> 20261109b); it is
        # a new tag, never a moved one.
        repository, _, tag = dev.DEV_IMAGE.partition(":")
        self.assertEqual(repository, "marcpawl/esp-idf")
        self.assertRegex(tag, r"^\d{8}[a-z]?$")

    def test_dockerfile_extends_the_official_espressif_image(self):
        # The pinned image is the official ESP-IDF v6.1 image plus project
        # tooling; AGENTS.md's toolchain note relies on this.
        dockerfile = (dev.REPO_ROOT / "docker" / "Dockerfile").read_text()
        self.assertIn("FROM espressif/idf:release-v6.1", dockerfile)

    def test_spec_names_the_pinned_image(self):
        # The spec's environment table is the first thing a new contributor
        # reads, so it must not contradict the pinned image. (The spec keeps no
        # change history of its own; git log is the record.)
        spec = (dev.REPO_ROOT / "doc" / "Specification.md").read_text()
        self.assertIn(dev.DEV_IMAGE, spec)

    def test_local_image_is_not_the_pinned_tag(self):
        # `image` (a local rebuild) must not overwrite the pinned tag, which
        # would silently swap the toolchain under a developer.
        self.assertNotEqual(dev.LOCAL_IMAGE, dev.DEV_IMAGE)

    def test_image_builds_from_the_docker_directory(self):
        # Regression: the Dockerfile moved into `docker/`, but `image` still
        # used the repo root as its build context, so `docker build` found no
        # Dockerfile and the command failed.
        self.assertEqual(
            dev._image_command(),
            ["docker", "build", "-t", dev.LOCAL_IMAGE, "-f",
             "docker/Dockerfile", "docker"],
        )
        # The named Dockerfile must be the one that exists, and the context
        # must be its own directory (compose's `build.context: .`).
        self.assertTrue((dev.REPO_ROOT / "docker" / "Dockerfile").is_file())

    def test_image_runs_the_build_outside_the_container(self):
        calls = []
        original_run, original_in_container = dev.run, dev.is_in_container
        try:
            dev.run = lambda cmd, cwd=dev.REPO_ROOT: calls.append(cmd) or 0
            dev.is_in_container = lambda: False
            self.assertEqual(dev.cmd_image(), 0)
        finally:
            dev.run, dev.is_in_container = original_run, original_in_container
        self.assertEqual(calls, [dev._image_command()])

    def test_image_refuses_to_build_inside_the_container(self):
        # There is no Docker daemon in the dev container, so the build must be
        # started from the host.
        calls = []
        original_run, original_in_container = dev.run, dev.is_in_container
        err = io.StringIO()
        try:
            dev.run = lambda cmd, cwd=dev.REPO_ROOT: calls.append(cmd) or 0
            dev.is_in_container = lambda: True
            with redirect_stderr(err):
                rc = dev.cmd_image()
        finally:
            dev.run, dev.is_in_container = original_run, original_in_container
        self.assertEqual(rc, 1)
        self.assertEqual(calls, [], "no image may be built in the container")

    def test_image_puts_dev_py_on_the_path(self):
        # `dev.py` is added to PATH so it can be run as `dev.py` from anywhere
        # in the container. A PATH entry is a *directory*: listing the file
        # itself (`/project/scripts/dev.py`) never resolves.
        dockerfile = (dev.REPO_ROOT / "docker" / "Dockerfile").read_text()
        self.assertIn("/etc/profile.d/dev.py-path.sh", dockerfile)
        self.assertIn("PATH=/project/scripts:", dockerfile)
        self.assertNotIn("PATH=/project/scripts/dev.py", dockerfile)
        # One script, sourced by both entry points: `/etc/profile.d` covers
        # non-interactive login shells (`dev.py shell` runs `bash -l -c`) for
        # any uid, and `.bashrc` covers a non-login interactive `bash`, which
        # does not read the profile.
        self.assertIn("source /etc/profile.d/dev.py-path.sh", dockerfile)
        # `/project` is the compose bind mount of the repo root.
        compose = (dev.REPO_ROOT / "docker" / "docker-compose.yml").read_text()
        self.assertIn("..:/project", compose)


class DevContainerUpTests(unittest.TestCase):
    """`dev.py up` starts the compose service used by the whole workflow."""

    def setUp(self):
        # `up` creates the host VS Code cache directory before starting the
        # container; keep that out of the developer's real home.
        patcher = mock.patch.object(dev, "_ensure_vscode_server_host_dir")
        self.addCleanup(patcher.stop)
        patcher.start()

    def test_up_is_registered_and_host_only(self):
        self.assertIn("up", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["up"], dev.cmd_up)
        self.assertTrue((dev.cmd_up.__doc__ or "").strip())

    def test_up_is_listed_in_the_command_table_help(self):
        output = subprocess.run(
            (sys.executable, str(dev.REPO_ROOT / "scripts" / "dev.py"),
             "--help"),
            cwd=dev.REPO_ROOT, capture_output=True, text=True, check=True,
        ).stdout
        self.assertIn("up", output)
        self.assertIn("Start the long-running dev container", output)

    def test_up_uses_the_repository_compose_file_and_dev_service(self):
        self.assertEqual(
            dev._compose_command("up", "-d", dev.DEV_SSH_SERVICE),
            [
                "docker", "compose", "-f", "docker/docker-compose.yml",
                "up", "-d", "dev",
            ],
        )

    def test_up_refuses_to_run_inside_the_container(self):
        calls = []
        original_in_container, original_run = dev.is_in_container, dev.run
        err = io.StringIO()
        try:
            dev.is_in_container = lambda: True
            dev.run = (
                lambda cmd, cwd=dev.REPO_ROOT:
                calls.append(list(cmd)) or 0
            )
            with redirect_stderr(err):
                rc = dev.cmd_up()
        finally:
            dev.is_in_container, dev.run = original_in_container, original_run
        self.assertEqual(rc, 1)
        self.assertEqual(calls, [])
        self.assertIn("run this on the host", err.getvalue())

    def test_up_starts_the_detached_container_on_the_host(self):
        calls = []
        original_in_container, original_run = dev.is_in_container, dev.run
        try:
            dev.is_in_container = lambda: False
            dev.run = (
                lambda cmd, cwd=dev.REPO_ROOT:
                calls.append(list(cmd)) or 0
            )
            self.assertEqual(dev.cmd_up(), 0)
        finally:
            dev.is_in_container, dev.run = original_in_container, original_run
        self.assertEqual(
            calls,
            [[
                "docker", "compose", "-f", "docker/docker-compose.yml",
                "up", "-d", "dev",
            ]],
        )


class DevContainerDownTests(unittest.TestCase):
    """`dev.py down` removes the compose service used by the workflow."""

    def test_down_is_registered_and_host_only(self):
        self.assertIn("down", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["down"], dev.cmd_down)
        self.assertTrue((dev.cmd_down.__doc__ or "").strip())

    def test_down_is_listed_in_the_command_table_help(self):
        output = subprocess.run(
            (sys.executable, str(dev.REPO_ROOT / "scripts" / "dev.py"),
             "--help"),
            cwd=dev.REPO_ROOT, capture_output=True, text=True, check=True,
        ).stdout
        self.assertIn("down", output)
        self.assertIn("Stop and remove the long-running dev container",
                      output)

    def test_down_uses_the_repository_compose_file(self):
        self.assertEqual(
            dev._compose_command("down", "--remove-orphans"),
            [
                "docker", "compose", "-f", "docker/docker-compose.yml",
                "down", "--remove-orphans",
            ],
        )

    def test_down_refuses_to_run_inside_the_container(self):
        err = io.StringIO()
        with mock.patch.object(dev, "is_in_container", return_value=True), \
                mock.patch.object(dev, "run") as runner, \
                redirect_stderr(err):
            rc = dev.cmd_down()
        self.assertEqual(rc, 1)
        runner.assert_not_called()
        self.assertIn("run this on the host", err.getvalue())

    def test_down_stops_the_container_on_the_host(self):
        with mock.patch.object(dev, "is_in_container", return_value=False), \
                mock.patch.object(dev, "run", return_value=0) as runner:
            self.assertEqual(dev.cmd_down(), 0)
        runner.assert_called_once_with(
            dev._compose_command("down", "--remove-orphans"),
        )


class VscodeServerPersistenceTests(unittest.TestCase):
    """The VS Code server survives container recreation.

    Remote-SSH and the Dev Containers extension install the server into the
    container's `~/.vscode-server`. Without a host bind mount every recreated
    container downloads it again, so the cache lives on the host and `dev.py`
    creates it with the caller's ownership before Docker can create it as
    root (which the container user could not write).
    """

    def _compose(self) -> str:
        return (dev.REPO_ROOT / "docker" / "docker-compose.yml").read_text()

    def test_compose_mounts_the_host_directory_at_the_image_home(self):
        text = self._compose()
        self.assertIn(
            f"{dev.VSCODE_SERVER_CACHE}:/home/dev/.vscode-server", text
        )

    def test_compose_does_not_mount_it_over_tmp(self):
        # The cache is private to the host user (mode 0750). A uid whose
        # container HOME is /tmp would be denied instead of falling back to an
        # ephemeral install, so that path must stay a plain container dir.
        self.assertNotIn("/tmp/.vscode-server", self._compose())

    def test_compose_mounts_it_read_write(self):
        # A `:ro` mount would leave the container unable to install anything.
        for line in self._compose().splitlines():
            if "/.vscode-server" in line and line.strip().startswith("- "):
                self.assertNotIn(":ro", line)

    def test_host_directory_is_created_with_the_callers_ownership(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = dev._ensure_vscode_server_host_dir(Path(tmp))
            self.assertEqual(path, Path(tmp) / dev.VSCODE_SERVER_CACHE)
            self.assertTrue(path.is_dir())
            status = path.stat()
            self.assertEqual(
                (status.st_uid, status.st_gid), (os.getuid(), os.getgid())
            )

    def test_an_existing_directory_and_its_contents_are_kept(self):
        with tempfile.TemporaryDirectory() as tmp:
            first = dev._ensure_vscode_server_host_dir(Path(tmp))
            marker = first / "keep"
            marker.write_text("seeded")
            second = dev._ensure_vscode_server_host_dir(Path(tmp))
            self.assertEqual(first, second)
            self.assertEqual(marker.read_text(), "seeded")

    def test_a_directory_the_container_cannot_write_is_reported(self):
        # Docker creates a missing bind source as root:root. Say so, with the
        # fix, instead of letting VS Code fail with an install error later.
        with tempfile.TemporaryDirectory() as tmp:
            (Path(tmp) / dev.VSCODE_SERVER_CACHE).mkdir(parents=True)
            err = io.StringIO()
            with mock.patch.object(dev.os, "access", return_value=False), \
                    redirect_stderr(err):
                result = dev._ensure_vscode_server_host_dir(Path(tmp))
        self.assertIsNone(result)
        self.assertIn("not writable", err.getvalue())
        self.assertIn("chown", err.getvalue())

    def test_compose_run_creates_it_before_starting_a_container(self):
        with mock.patch.object(
                    dev, "_ensure_vscode_server_host_dir") as ensured, \
                mock.patch.object(dev, "_ensure_clasp_credentials_file"), \
                mock.patch.object(dev, "run", return_value=0):
            dev.compose_run(["dev.py", "build"])
        ensured.assert_called_once_with()

    def test_up_creates_it_before_starting_the_container(self):
        with mock.patch.object(dev, "is_in_container", return_value=False), \
                mock.patch.object(dev, "run", return_value=0), \
                mock.patch.object(
                    dev, "_ensure_vscode_server_host_dir") as ensured:
            self.assertEqual(dev.cmd_up(), 0)
        ensured.assert_called_once_with()

    def test_ssh_container_start_creates_it_too(self):
        # `ssh` and the CLion helpers start the container through this helper,
        # so a container started without `up` must also get the cache.
        with mock.patch.object(dev, "run", return_value=0), \
                mock.patch.object(
                    dev, "_published_ssh_port", return_value=2222), \
                mock.patch.object(dev, "_wait_for_ssh", return_value=True), \
                mock.patch.object(
                    dev, "_ensure_vscode_server_host_dir") as ensured:
            self.assertEqual(dev._ensure_ssh_service(), (0, 2222))
        ensured.assert_called_once_with()


class VscodeArchiveTests(unittest.TestCase):
    """`dev.py vscode-archive` seeds the VS Code server cache from a tarball.

    The VS Code CLI treats `cli/servers/<Quality>-<commit>` as installed as
    soon as the directory exists, without checking it, so the command must
    only create a complete entry and must never trust a mismatched archive.
    """

    COMMIT = "661626d0e72f97806550790a98fb87116c9db825"

    def _archive(
        self, directory: Path, commit: str, name: str | None = None
    ) -> Path:
        """A minimal server tarball, shaped like the CDN's."""
        name = name or f"vscode-server-linux-x64-{commit}.tar.gz"
        path = directory / name
        files = {
            "product.json": json.dumps(
                {"commit": commit, "quality": "stable"}
            ),
            "bin/code-server": "#!/bin/sh\nexit 0\n",
        }
        with tarfile.open(path, "w:gz") as tar:
            for member, text in files.items():
                data = text.encode()
                info = tarfile.TarInfo(f"vscode-server-linux-x64/{member}")
                info.size = len(data)
                info.mode = 0o755
                tar.addfile(info, io.BytesIO(data))
        return path

    def _seed(self, home: Path, **kwargs) -> tuple[int, str, str]:
        """Run the command against a temporary home, capturing its output."""
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            rc = dev.cmd_vscode_archive(home=home, **kwargs)
        return rc, out.getvalue(), err.getvalue()

    def _server(self, home: Path) -> Path:
        return (
            home / dev.VSCODE_SERVER_CACHE / "cli" / "servers"
            / f"Stable-{self.COMMIT}" / "server"
        )

    def test_is_registered_and_has_help(self):
        self.assertIn("vscode-archive", dev.COMMANDS)
        self.assertIs(
            dev.COMMANDS["vscode-archive"], dev.cmd_vscode_archive
        )
        self.assertTrue((dev.cmd_vscode_archive.__doc__ or "").strip())

    def test_help_names_its_options(self):
        output = subprocess.run(
            (sys.executable, str(dev.REPO_ROOT / "scripts" / "dev.py"),
             "vscode-archive", "--help"),
            cwd=dev.REPO_ROOT, capture_output=True, text=True, check=True,
        ).stdout
        for option in ("--commit", "--quality", "--force"):
            self.assertIn(option, output)

    def test_url_is_the_commit_specific_archive(self):
        self.assertEqual(
            dev._vscode_server_url(self.COMMIT, "x64", "stable"),
            "https://update.code.visualstudio.com/commit:"
            f"{self.COMMIT}/server-linux-x64/stable",
        )

    def test_quality_names_match_the_cli_cache_and_url(self):
        self.assertEqual(dev._vscode_quality("stable"), ("Stable", "stable"))
        self.assertEqual(
            dev._vscode_quality("Insider"), ("Insiders", "insider")
        )
        self.assertEqual(
            dev._vscode_quality("insiders"), ("Insiders", "insider")
        )
        self.assertEqual(
            dev._vscode_quality("exploration"),
            ("Exploration", "exploration"),
        )
        self.assertIsNone(dev._vscode_quality("nightly"))

    def test_version_output_gives_commit_and_platform(self):
        output = f"1.148.0\n{self.COMMIT}\nx64\n"
        self.assertEqual(
            dev._vscode_version_fields(output), (self.COMMIT, "x64")
        )
        self.assertEqual(dev._vscode_version_fields("garbage"), (None, None))

    def test_architecture_tokens(self):
        self.assertEqual(dev._host_server_arch("x86_64"), "x64")
        self.assertEqual(dev._host_server_arch("aarch64"), "arm64")
        self.assertIsNone(dev._host_server_arch("riscv64"))

    def test_archive_and_cache_paths(self):
        downloads = Path("/d")
        self.assertEqual(
            dev._vscode_archive_path(downloads, self.COMMIT, "x64"),
            downloads / f"vscode-server-linux-x64-{self.COMMIT}.tar.gz",
        )
        self.assertEqual(
            dev._vscode_cached_server_dir(Path("/c"), "Stable", self.COMMIT),
            Path("/c") / "cli" / "servers" / f"Stable-{self.COMMIT}",
        )

    def test_install_uses_the_cli_and_its_product_json(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "bin").mkdir()
            executable = root / "bin" / "code"
            executable.write_text("#!/bin/sh\n")
            product = root / "resources" / "app"
            product.mkdir(parents=True)
            (product / "product.json").write_text(
                json.dumps({"quality": "insider"})
            )
            completed = subprocess.CompletedProcess(
                [str(executable)], 0,
                f"1.148.0\n{self.COMMIT}\nx64\n", "",
            )
            with mock.patch.object(
                    dev.subprocess, "run", return_value=completed):
                install = dev._vscode_install(str(executable))
        self.assertEqual(install.commit, self.COMMIT)
        self.assertEqual(install.quality, "insider")
        self.assertEqual(install.arch, "x64")

    def test_seeds_from_a_cached_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            home = Path(tmp)
            downloads = home / "Downloads"
            downloads.mkdir()
            archive = self._archive(downloads, self.COMMIT)
            with mock.patch.object(dev, "_download_file") as downloader:
                rc, out, err = self._seed(home, commit=self.COMMIT)
        self.assertEqual(rc, 0, err)
        downloader.assert_not_called()
        self.assertIn(f"reusing {archive}", out)
        self.assertIn("seeded", out)

    def test_seeds_the_payload_without_the_archive_root(self):
        with tempfile.TemporaryDirectory() as tmp:
            home = Path(tmp)
            (home / "Downloads").mkdir()
            self._archive(home / "Downloads", self.COMMIT)
            rc, _, err = self._seed(home, commit=self.COMMIT)
            self.assertEqual(rc, 0, err)
            server = self._server(home)
            self.assertTrue((server / "bin" / "code-server").is_file())
            self.assertTrue((server / "product.json").is_file())
            self.assertFalse((server / "vscode-server-linux-x64").exists())
            # No staging directory may be left behind.
            self.assertEqual(
                [p.name for p in server.parent.parent.iterdir()
                 if ".staging-" in p.name],
                [],
            )

    def test_downloads_when_no_archive_is_cached(self):
        with tempfile.TemporaryDirectory() as tmp:
            home = Path(tmp)

            def download(url, destination):
                self.assertEqual(
                    url, dev._vscode_server_url(self.COMMIT, "x64", "stable")
                )
                self._archive(
                    destination.parent, self.COMMIT, destination.name
                )
                return 0

            with mock.patch.object(
                        dev, "_download_file", side_effect=download), \
                    mock.patch.object(
                        dev, "_host_server_arch", return_value="x64"):
                rc, out, err = self._seed(home, commit=self.COMMIT)
            self.assertEqual(rc, 0, err)
            self.assertIn("downloading", out)
            self.assertTrue((self._server(home) / "product.json").is_file())

    def test_a_seeded_server_is_reused_without_downloading(self):
        with tempfile.TemporaryDirectory() as tmp:
            home = Path(tmp)
            (home / "Downloads").mkdir()
            self._archive(home / "Downloads", self.COMMIT)
            with mock.patch.object(dev, "_download_file") as downloader:
                self._seed(home, commit=self.COMMIT)
                rc, out, err = self._seed(home, commit=self.COMMIT)
        self.assertEqual(rc, 0, err)
        downloader.assert_not_called()
        self.assertIn("already seeded", out)

    def test_refuses_an_archive_for_another_commit(self):
        with tempfile.TemporaryDirectory() as tmp:
            home = Path(tmp)
            (home / "Downloads").mkdir()
            self._archive(
                home / "Downloads", "0" * 40,
                f"vscode-server-linux-x64-{self.COMMIT}.tar.gz",
            )
            rc, _, err = self._seed(home, commit=self.COMMIT)
            self.assertEqual(rc, 1)
            self.assertIn("contains commit", err)
            # The cache entry must not appear: the CLI would trust it.
            self.assertFalse(self._server(home).parent.exists())

    def test_force_replaces_an_incomplete_entry(self):
        with tempfile.TemporaryDirectory() as tmp:
            home = Path(tmp)
            (home / "Downloads").mkdir()
            self._archive(home / "Downloads", self.COMMIT)
            entry = self._server(home).parent
            entry.mkdir(parents=True)
            (entry / "junk").write_text("broken")
            rc, _, err = self._seed(home, commit=self.COMMIT)
            self.assertEqual(rc, 1)
            self.assertIn("--force", err)
            rc, _, err = self._seed(home, commit=self.COMMIT, force=True)
            self.assertEqual(rc, 0, err)
            self.assertFalse((entry / "junk").exists())
            self.assertTrue((entry / "server" / "product.json").is_file())

    def test_refuses_to_run_inside_the_container(self):
        err = io.StringIO()
        with mock.patch.object(
                dev, "is_in_container", return_value=True), \
                redirect_stderr(err):
            rc = dev.cmd_vscode_archive(home=Path("/nonexistent"))
        self.assertEqual(rc, 1)
        self.assertIn("run this on the host", err.getvalue())

    def test_requires_a_commit_when_no_cli_is_installed(self):
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(
                    dev, "_local_vscode_install", return_value=None):
            err = io.StringIO()
            with redirect_stderr(err):
                rc = dev.cmd_vscode_archive(home=Path(tmp))
        self.assertEqual(rc, 1)
        self.assertIn("--commit", err.getvalue())

    def test_rejects_a_commit_that_is_not_hex(self):
        with tempfile.TemporaryDirectory() as tmp:
            err = io.StringIO()
            with redirect_stderr(err):
                rc = dev.cmd_vscode_archive(home=Path(tmp), commit="main")
        self.assertEqual(rc, 1)
        self.assertIn("40-hex", err.getvalue())


class WifiContainerCommandTests(unittest.TestCase):
    """`dev.py wifi` uses the opt-in profile and leaves `--user` alone."""

    def test_wifi_is_registered_and_has_help(self):
        self.assertIn("wifi", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["wifi"], dev.cmd_wifi)
        self.assertTrue((dev.cmd_wifi.__doc__ or "").strip())

    def test_compose_defines_an_opt_in_root_service(self):
        text = (dev.REPO_ROOT / "docker" / "docker-compose.yml").read_text()
        self.assertIn('  wifi:\n', text)
        self.assertIn('profiles: ["wifi"]', text)
        self.assertIn('user: "0:0"', text)
        self.assertIn("network_mode: host", text)
        for capability in ("NET_ADMIN", "NET_RAW", "SYS_MODULE"):
            self.assertIn(capability, text)
        self.assertIn(
            'entrypoint: ["/bin/bash", "/project/docker/wifi-entrypoint.sh"]',
            text,
        )

    def test_wifi_entrypoint_drops_to_the_project_owner(self):
        script = (
            dev.REPO_ROOT / "docker" / "wifi-entrypoint.sh"
        ).read_text()
        self.assertIn("stat -c '%u' /project", script)
        self.assertIn("stat -c '%g' /project", script)
        self.assertIn('--reuid="$target_uid"', script)
        self.assertIn('--regid="$target_gid"', script)
        self.assertIn("--clear-groups", script)
        self.assertIn('exec /opt/esp/entrypoint.sh "$@"', script)

    def test_wifi_entrypoint_keeps_the_hwsim_capabilities_ambient(self):
        script = (
            dev.REPO_ROOT / "docker" / "wifi-entrypoint.sh"
        ).read_text()
        self.assertIn(
            "--inh-caps=+net_admin,+net_raw,+sys_module", script
        )
        self.assertIn(
            "--ambient-caps=+net_admin,+net_raw,+sys_module", script
        )
        for capability in ("net_admin", "net_raw", "sys_module"):
            self.assertIn(capability, script)

    def test_compose_gives_the_wifi_container_its_own_hostname(self):
        # Host networking otherwise reports the host's name, so the prompt
        # would look exactly like the host's. The name must be on the wifi
        # service, not merely somewhere in the file.
        text = (dev.REPO_ROOT / "docker" / "docker-compose.yml").read_text()
        wifi = text.split("  wifi:\n", 1)[1].split("\nvolumes:", 1)[0]
        self.assertIn("hostname: devwifi", wifi)
        self.assertNotIn("hostname: esp32dev", wifi)

    def test_image_carries_the_wireless_tools(self):
        text = (dev.REPO_ROOT / "docker" / "Dockerfile").read_text()
        for package in ("hostapd", "wpasupplicant", "iw", "iproute2",
                        "dnsmasq", "kmod"):
            self.assertIn(package, text)

    def test_interactive_command_leaves_the_drop_to_the_entrypoint(self):
        # The container must start as root so the wrapper receives the
        # capabilities; it then drops to the work tree's owner itself.
        self.assertEqual(
            dev._wifi_command([]),
            [
                "docker", "compose", "-f", "docker/docker-compose.yml",
                "--profile", "wifi", "run", "--rm", "wifi",
            ],
        )

    def test_extra_arguments_run_through_a_login_shell(self):
        self.assertEqual(
            dev._wifi_command(["idf.py", "build", "|", "tee", "log"]),
            [
                "docker", "compose", "-f", "docker/docker-compose.yml",
                "--profile", "wifi", "run", "--rm", "wifi", "bash", "-l",
                "-c", "idf.py build | tee log",
            ],
        )

    def test_wifi_refuses_to_run_inside_the_container(self):
        err = io.StringIO()
        with mock.patch.object(dev, "is_in_container", return_value=True), \
                mock.patch.object(dev, "run") as runner, \
                redirect_stderr(err):
            rc = dev.cmd_wifi(["true"])
        self.assertEqual(rc, 1)
        runner.assert_not_called()
        self.assertIn("run this on the host", err.getvalue())

    def test_wifi_runs_the_helper_on_the_host(self):
        with mock.patch.object(dev, "is_in_container", return_value=False), \
                mock.patch.object(dev, "run", return_value=0) as runner:
            self.assertEqual(dev.cmd_wifi(["true"]), 0)
        runner.assert_called_once_with(
            dev._wifi_command(["true"]),
        )

    def test_main_passes_an_empty_command_to_wifi(self):
        prog = str(dev.REPO_ROOT / "scripts" / "dev.py")
        with mock.patch.object(dev, "cmd_wifi", return_value=0) as command:
            self.assertEqual(dev.main([prog, "wifi"]), 0)
        command.assert_called_once_with([])


class DevImageShellTests(unittest.TestCase):
    """`dev.py` resolves inside the pinned image, for every kind of shell.

    The `DevImageTests` above only read the Dockerfile as text, which cannot
    show that bash ever sources what the image installs. These probes run the
    pinned image in a throwaway container with the repository mounted at
    `/project`, exactly as `docker-compose.yml` mounts it, and ask each shell
    where `dev.py` is.

    This is why `self-check` stays host-only: the host has a Docker daemon,
    the container does not. A host that cannot run the image fails the probes
    with the command that fetches it, rather than skipping: a silent skip
    would let a renamed tag or an unpulled image pass the gate.
    """

    DEV_PY = "/project/scripts/dev.py"
    TIMEOUT_SECONDS = 300
    # A probe's answer is marked so it can be found among the ESP-IDF startup
    # chatter an interactive shell prints.
    MARKER = "dev-py-probe:"

    def _require_image(self) -> None:
        """Fail, naming the way out, when the probes cannot run.

        Deliberately a failure and not a skip: the probes prove that the
        *published* image puts `dev.py` on PATH, so being unable to run it is
        a broken check, not an inapplicable one.
        """
        if dev.is_in_container():
            self.fail(
                "no Docker daemon inside the dev container: run "
                "./scripts/dev.py self-check on the host, which can start "
                "the image"
            )
        if shutil.which("docker") is None:
            self.fail(
                "docker is not installed on this host, so the pinned dev "
                "image cannot be probed. Install Docker, then run "
                "./scripts/dev.py pull (or the same pull from compose: "
                "docker compose -f docker/docker-compose.yml pull)"
            )
        if not self._image_present():
            self.fail(
                f"the dev image {dev.DEV_IMAGE} is not present. Pull it "
                "first with ./scripts/dev.py pull (or "
                "docker compose -f docker/docker-compose.yml pull)"
            )

    @staticmethod
    def _image_present() -> bool:
        result = subprocess.run(
            ["docker", "image", "inspect", dev.DEV_IMAGE],
            capture_output=True,
            text=True,
        )
        return result.returncode == 0

    def _bash(self, options: str, script: str,
              user: str | None = None) -> list[str]:
        """Run `script` in the image under `bash <options>`; return its lines.

        `user` is the `--user` value; the default is the image's own user.
        """
        self._require_image()
        command = [
            "docker", "run", "--rm", "--entrypoint", "bash",
            "-v", f"{dev.REPO_ROOT}:/project",
        ]
        if user is not None:
            command += ["--user", user]
        command += [dev.DEV_IMAGE, options, script]
        result = subprocess.run(
            command,
            capture_output=True,
            text=True,
            timeout=self.TIMEOUT_SECONDS,
        )
        self.assertEqual(
            result.returncode,
            0,
            f"bash {options} failed ({result.returncode}):\n"
            f"{result.stdout}\n{result.stderr}",
        )
        return result.stdout.splitlines()

    def _probe(self, options: str, user: str | None = None) -> list[str]:
        """The `command -v dev.py` answer, one path per line."""
        lines = self._bash(options, "command -v dev.py", user=user)
        return [line for line in lines if line.startswith("/")]

    def test_non_interactive_login_shell_resolves_dev_py(self):
        # The shape `./scripts/dev.py shell dev.py build` runs: `bash -l -c`.
        # A `.bashrc`-only entry is invisible here, which was the bug.
        self.assertEqual(self._probe("-lc"), [self.DEV_PY])

    def test_interactive_login_shell_resolves_dev_py(self):
        self.assertIn(self.DEV_PY, self._probe("-lic"))

    def test_non_login_interactive_shell_resolves_dev_py(self):
        # A bare `bash` (`docker compose run --rm dev bash`) reads only
        # `.bashrc`, which sources the same `/etc/profile.d` script.
        self.assertIn(self.DEV_PY, self._probe("-ic"))

    def test_a_calling_uid_without_a_passwd_entry_resolves_dev_py(self):
        # CI's runner is uid 1001 and has no passwd entry in the image; the
        # entry must therefore not live in one user's home directory.
        self.assertEqual(
            self._probe("-lc", user="1001:1001"), [self.DEV_PY]
        )

    def test_the_path_entry_is_added_once(self):
        # `.bashrc` sources the `/etc/profile.d` script that a login shell has
        # already run, so the directory must not appear twice.
        lines = self._bash(
            "-lic", f'echo "{self.MARKER}$PATH"'
        )
        answer = [
            line for line in lines if line.startswith(self.MARKER)
        ]
        self.assertTrue(answer, f"no PATH in output: {lines}")
        path = answer[-1].split(self.MARKER, 1)[1]
        self.assertEqual(path.split(":").count("/project/scripts"), 1)


class DevContainerTests(unittest.TestCase):
    """`.devcontainer/devcontainer.json` matches the prebuilt image.

    The Dev Container reuses the compose service, so it must not contradict
    what the pinned image provides: the image keeps its tools in /opt/esp (not
    the classic per-user `~/.espressif`), and it already has the toolchain and
    Python venv installed, so there is nothing to install at create time.
    """

    @staticmethod
    def _strip_jsonc(text: str) -> str:
        """Drop `//` comments and trailing commas so `json` can parse it.

        `devcontainer.json` is JSONC. Only whole-line `//` comments are
        stripped, which is all this file uses and all `//` inside string
        values (there are none here) would break.
        """
        without_comments = re.sub(r"^\s*//.*$", "", text, flags=re.MULTILINE)
        return re.sub(r",(\s*[}\]])", r"\1", without_comments)

    def _devcontainer(self) -> dict:
        """The parsed devcontainer.json (so assertions ignore comments)."""
        path = dev.REPO_ROOT / ".devcontainer" / "devcontainer.json"
        return json.loads(self._strip_jsonc(path.read_text()))

    def test_tools_path_matches_the_image(self):
        # The image sets IDF_TOOLS_PATH=/opt/esp; pointing IDE processes at
        # ~/.espressif would make them look in an empty directory.
        self.assertEqual(
            self._devcontainer()["remoteEnv"]["IDF_TOOLS_PATH"],
            "/opt/esp",
        )

    def test_does_not_reinstall_into_a_prebuilt_image(self):
        # `install.sh` / `install-python-env` are baked into the image already;
        # running them per container create only adds latency.
        command = self._devcontainer()["postCreateCommand"]
        self.assertNotIn("install-python-env", command)
        self.assertNotIn("install.sh", command)

    def test_post_create_verifies_the_toolchain(self):
        # Whatever the create hook runs, it must fail loudly if the pinned
        # image is missing or the ESP-IDF environment cannot be sourced.
        self.assertIn(
            "idf.py --version", self._devcontainer()["postCreateCommand"]
        )

    def test_uses_the_compose_dev_service(self):
        # The Dev Container must not define its own image: it inherits the
        # pinned one from docker-compose.yml.
        text = self._devcontainer()
        self.assertEqual(
            text["dockerComposeFile"], "../docker/docker-compose.yml"
        )
        self.assertEqual(text["service"], "dev")
        self.assertNotIn("image", text)
        self.assertNotIn("build", text)

    def test_inherits_the_host_home_mounts_from_compose(self):
        # The Dev Container reuses the compose service, so `~/.ssh`,
        # and `~/.config/gh` are inherited. A `mounts` entry here
        # would layer another mount over the compose one, shadowing its source,
        # so all of them must stay in docker-compose.yml alone.
        text = (
            dev.REPO_ROOT / ".devcontainer" / "devcontainer.json"
        ).read_text()
        self.assertNotIn('"mounts"', text)


class SshContainerSetupTests(unittest.TestCase):
    """The image and compose expose sshd the way `dev.py ssh` expects."""

    def _dockerfile(self) -> str:
        return (dev.REPO_ROOT / "docker" / "Dockerfile").read_text()

    def test_image_installs_the_ssh_server(self):
        self.assertIn("openssh-server", self._dockerfile())

    def test_image_configures_key_only_ssh(self):
        dockerfile = self._dockerfile()
        self.assertIn("/etc/ssh/dev_sshd_config", dockerfile)
        self.assertIn("PasswordAuthentication no", dockerfile)
        self.assertIn("PermitRootLogin no", dockerfile)
        # The host's own keys reach the container through the read-only
        # `~/.ssh` mount, so sshd must read them from there.
        self.assertIn("/home/dev/.ssh/authorized_keys", dockerfile)
        self.assertIn("/home/dev/.ssh/id_ed25519.pub", dockerfile)

    def test_image_starts_sshd_and_keeps_the_original_entrypoint(self):
        dockerfile = self._dockerfile()
        self.assertIn("/usr/local/bin/dev-ssh-server", dockerfile)
        self.assertIn('exec /opt/esp/entrypoint.sh "$@"', dockerfile)

    def test_compose_publishes_ssh_on_loopback_only(self):
        compose = (dev.REPO_ROOT / "docker" / "docker-compose.yml").read_text()
        self.assertIn("127.0.0.1:${DEV_SSH_PORT:-2222}:2222", compose)
        self.assertNotIn("0.0.0.0:2222:2222", compose)

    def test_compose_gives_the_container_a_stable_hostname(self):
        compose = (dev.REPO_ROOT / "docker" / "docker-compose.yml").read_text()
        self.assertIn("hostname: esp32dev", compose)

    def test_compose_bootstraps_idf_for_plain_ssh(self):
        # sshd clears IDF_PATH/IDF_TOOLS_PATH, so a login shell needs them
        # from /etc/profile.d before ~/.bashrc sources export.sh.
        compose = (dev.REPO_ROOT / "docker" / "docker-compose.yml").read_text()
        self.assertIn(
            "./esp-idf-profile.sh:/etc/profile.d/esp-idf.sh:ro", compose
        )
        profile = (
            dev.REPO_ROOT / "docker" / "esp-idf-profile.sh"
        ).read_text()
        self.assertIn(
            'IDF_TOOLS_PATH="${IDF_TOOLS_PATH:-/opt/esp}"', profile
        )
        self.assertIn('IDF_PATH="${IDF_PATH:-/opt/esp/idf}"', profile)

    def test_devcontainer_forwards_the_ssh_port(self):
        text = (
            dev.REPO_ROOT / ".devcontainer" / "devcontainer.json"
        ).read_text()
        self.assertIn('"forwardPorts": [443, 2222]', text)


class ContainerMarkerTests(unittest.TestCase):
    """The container is detected by a marker file, not the environment.

    sshd starts sessions without the container's environment, so an
    environment variable made a build over SSH look like a host build.
    """

    def test_marker_names_the_guards_path(self):
        self.assertEqual(
            dev.DEV_CONTAINER_MARKER, "/etc/esp32-sensors-dev-container"
        )

    def test_image_creates_the_marker(self):
        dockerfile = (dev.REPO_ROOT / "docker" / "Dockerfile").read_text()
        self.assertIn(
            "touch /etc/esp32-sensors-dev-container", dockerfile
        )

    def test_build_guards_check_the_marker(self):
        for name in ("CMakeLists.txt", "mcgowan/CMakeLists.txt"):
            text = (dev.REPO_ROOT / name).read_text()
            self.assertIn(
                'if(NOT EXISTS "/etc/esp32-sensors-dev-container")', text
            )
            self.assertNotIn("DOCKER_IMAGE", text)


class ContainerUserTests(unittest.TestCase):
    """The container runs as the calling user, with a usable HOME.

    A bind mount does not translate uids: whatever uid the container runs as is
    the uid the host sees on the files it writes. So the container must run as
    the calling user (no chown, no userns remapping), and a uid that has no
    passwd entry inside the image needs HOME/CCACHE_DIR pinned, or ccache fails
    with "ccache: error: Permission denied" (which is what broke GitHub CI,
    whose runner is uid 1001).
    """

    def setUp(self):
        # `compose_run` creates the host VS Code cache directory; keep that out
        # of the developer's real home.
        patcher = mock.patch.object(dev, "_ensure_vscode_server_host_dir")
        self.addCleanup(patcher.stop)
        patcher.start()

    def test_container_user_is_the_calling_user(self):
        # Not the image's uid: the files the container writes land on the host
        # with this uid, and they must belong to whoever ran the command.
        self.assertEqual(
            dev._container_user(),
            f"{os.getuid()}:{os.getgid()}",
        )

    def test_image_user_keeps_the_image_home(self):
        # uid 1000 owns /home/dev, so nothing is overridden and the persisted
        # cache volume there keeps working.
        self.assertEqual(dev._container_environment("1000:1000"), [])

    def test_other_users_get_a_writable_home_and_ccache_dir(self):
        # A GitHub runner (1001) has no passwd entry, so $HOME is "/" and
        # ccache's cache dir becomes unusable.
        self.assertEqual(
            dev._container_environment("1001:1001"),
            ["-e", "HOME=/tmp", "-e", "CCACHE_DIR=/tmp/.cache/ccache"],
        )

    def test_ccache_dir_is_inside_the_pinned_home(self):
        flags = dev._container_environment("4242:4242")
        home = flags[flags.index("HOME=/tmp")].split("=", 1)[1]
        ccache = flags[flags.index("CCACHE_DIR=/tmp/.cache/ccache")]
        self.assertTrue(ccache.split("=", 1)[1].startswith(f"{home}/"))

    def test_compose_run_runs_as_the_calling_user(self):
        calls = []
        original = dev.run
        try:
            dev.run = (
                lambda cmd, cwd=dev.REPO_ROOT, echo=True:
                calls.append(list(cmd)) or 0
            )
            self.assertEqual(dev.compose_run(["dev.py", "build"]), 0)
        finally:
            dev.run = original
        command = calls[0]
        self.assertEqual(
            command[:6],
            [
                "docker",
                "compose",
                "-f",
                "docker/docker-compose.yml",
                "run",
                "--user",
            ],
        )
        self.assertEqual(command[6], dev._container_user())
        self.assertIn("--rm", command)
        # The re-executed command follows the service name.
        self.assertEqual(command[-2:], ["dev.py", "build"])

    def test_compose_run_passes_home_flags_before_the_service_name(self):
        # Independent of the uid running the tests: force the CI (non-1000)
        # environment so the `-e` flags are always present, then check they are
        # compose options (before the service name), not part of the command.
        calls = []
        original_run, original_env = dev.run, dev._container_environment
        try:
            dev.run = (
                lambda cmd, cwd=dev.REPO_ROOT, echo=True:
                calls.append(list(cmd)) or 0
            )
            dev._container_environment = lambda user: ["-e", "HOME=/tmp"]
            dev.compose_run(["dev.py", "build"])
        finally:
            dev.run, dev._container_environment = original_run, original_env
        command = calls[0]
        # Everything after the service name belongs to the command.
        self.assertLess(command.index("-e"), command.index("dev"))
        self.assertLess(command.index("--rm"), command.index("dev"))
        self.assertEqual(
            command[command.index("dev") + 1:], ["dev.py", "build"]
        )

    def test_compose_run_forwards_the_host_output_decision(self):
        # `docker compose run` gets no --tty, so the container copy must not
        # re-derive the mode from a terminal it does not have.
        calls = []
        original_run = dev.run
        try:
            dev.run = (
                lambda cmd, cwd=dev.REPO_ROOT, echo=True:
                calls.append((list(cmd), echo)) or 0
            )
            dev._set_quiet(True)
            dev.compose_run(["dev.py", "build"])
            dev._set_quiet(False)
            dev.compose_run(["dev.py", "build"])
        finally:
            dev.run = original_run
            dev._set_quiet(False)
        quiet_command, quiet_echo = calls[0]
        live_command, live_echo = calls[1]
        self.assertIn(f"{dev.OUTPUT_ENV}=quiet", quiet_command)
        self.assertFalse(quiet_echo)
        self.assertIn(f"{dev.OUTPUT_ENV}=live", live_command)
        self.assertTrue(live_echo)

    def test_compose_run_silences_the_entrypoint_banner_when_quiet(self):
        # `export.sh` prints ~18 banner lines before dev.py starts, so the
        # quiet path sources it with its output discarded instead of running
        # the image's entrypoint, and asks compose to skip its progress lines.
        calls = []
        original_run = dev.run
        try:
            dev.run = (
                lambda cmd, cwd=dev.REPO_ROOT, echo=True:
                calls.append(list(cmd)) or 0
            )
            dev._set_quiet(True)
            dev.compose_run(["dev.py", "format-check"])
            dev._set_quiet(False)
            dev.compose_run(["dev.py", "format-check"])
        finally:
            dev.run = original_run
            dev._set_quiet(False)
        quiet, live = calls
        self.assertEqual(
            quiet[quiet.index("--progress") + 1], "quiet"
        )
        self.assertEqual(
            quiet[quiet.index("--entrypoint") + 1], "/bin/bash"
        )
        script = quiet[quiet.index("-c") + 1]
        self.assertIn('"$IDF_PATH/export.sh" >/dev/null 2>&1', script)
        self.assertIn('exec "$@"', script)
        self.assertEqual(
            quiet[quiet.index("-c") + 2:], ["sh", "dev.py", "format-check"]
        )
        # The live path keeps the image entrypoint and compose's own progress.
        self.assertNotIn("--entrypoint", live)
        self.assertNotIn("--progress", live)


def _compose_home_bind_mounts() -> dict[str, tuple[str, str]]:
    """The host `$HOME` bind mounts in docker-compose.yml, keyed by target.

    Parses the `- ${HOME:?...}/<dir>:<target>[:<mode>]` entries of the `dev`
    service and returns `{target: (source, mode)}`, where `mode` is "ro" for a
    read-only mount and "rw" otherwise.

    The source starts with a `${HOME:?...}` expansion, which contains a colon
    of its own, so splitting has to skip past the closing brace first. Reading
    the file (rather than running `docker compose config`) keeps this
    dependency-free, so `self-check` needs no Docker.
    """
    compose = (dev.REPO_ROOT / "docker" / "docker-compose.yml").read_text()
    mounts = {}
    for line in compose.splitlines():
        entry = line.strip().removeprefix("- ").strip()
        if entry.startswith("#") or not entry.startswith("${HOME:"):
            continue
        brace = entry.index("}")
        suffix, _, rest = entry[brace + 1:].partition(":")
        source = entry[: brace + 1] + suffix
        target, _, mode = rest.partition(":")
        mounts[target] = (source, mode or "rw")
    return mounts


def _compose_dev_environment() -> dict[str, str | None]:
    """The `dev` service's `environment:` mapping in docker-compose.yml.

    Returns `{name: value}`, where `None` means the entry was written with no
    value at all. That is compose's spelling of "take it from the host
    environment": an unset host variable stays unset instead of being passed
    as an empty string (which tools like `gh` would read as a bad credential).

    Parsed line by line, like `_compose_home_bind_mounts`, so `self-check`
    needs no Docker and no YAML library. The block ends at the first line
    indented no deeper than the `environment:` key itself.
    """
    compose = (dev.REPO_ROOT / "docker" / "docker-compose.yml").read_text()
    lines = compose.splitlines()
    for index, line in enumerate(lines):
        stripped = line.strip()
        if stripped != "environment:":
            continue
        depth = len(line) - len(line.lstrip())
        environment: dict[str, str | None] = {}
        for entry in lines[index + 1:]:
            if not entry.strip() or entry.strip().startswith("#"):
                continue
            if len(entry) - len(entry.lstrip()) <= depth:
                return environment
            name, _, value = entry.strip().partition(":")
            environment[name] = value.strip() or None
        return environment
    raise AssertionError("docker-compose.yml has no `environment:` block")


class UbsanConfigurationTests(unittest.TestCase):
    """Every linux project builds our C++ code with fatal UBSan checks.

    This is a build-level gate rather than a `dev.py` option: all host
    builds get it, chip builds get none of it, and the runtime options in
    the container make a finding abort with a useful stack.
    """

    def test_every_linux_project_enables_ubsan(self):
        projects = [p for p in dev._discover_projects(dev.REPO_ROOT)
                    if p.target == "linux"]
        self.assertGreater(len(projects), 1)
        for project in projects:
            cmake = (project.directory / "CMakeLists.txt").read_text()
            with self.subTest(project=project.name):
                self.assertIn("cmake/ubsan.cmake", cmake)
                self.assertIn("thermo_enable_ubsan()", cmake)

    def test_chip_projects_do_not_enable_ubsan(self):
        for project in dev._discover_projects(dev.REPO_ROOT):
            if project.target == "linux":
                continue
            cmake = (project.directory / "CMakeLists.txt").read_text()
            with self.subTest(project=project.name):
                self.assertNotIn("ubsan", cmake)

    def test_helper_instruments_only_our_targets_and_aborts(self):
        helper = (dev.REPO_ROOT / "cmake" / "ubsan.cmake").read_text()
        self.assertIn("-fsanitize=undefined", helper)
        self.assertIn("-fno-sanitize-recover=all", helper)
        self.assertIn("thermo_own_component_targets(targets)", helper)
        self.assertIn("CONFIG_IDF_TARGET_LINUX", helper)

    def test_helper_skips_instrumentation_for_the_analyzer_gate(self):
        # GCC's analyzer reads UBSan instrumentation as uninitialised reads;
        # running both in one translation unit fails on untouched code.
        helper = (dev.REPO_ROOT / "cmake" / "ubsan.cmake").read_text()
        self.assertIn("THERMO_GCC_ANALYZER", helper)

    def test_compose_sets_fatal_ubsan_runtime_options(self):
        options = _compose_dev_environment().get("UBSAN_OPTIONS", "")
        options = options.strip('"')
        self.assertIn("halt_on_error=1", options)
        self.assertIn("print_stacktrace=1", options)


class AddressSanitizerTests(unittest.TestCase):
    """Every linux project builds our C++ code with fatal ASan checks.

    `-g` and frame pointers are pinned so a report has a usable stack,
    and chip builds must see none of the sanitizer flags.
    """

    def test_every_linux_project_enables_asan(self):
        projects = [p for p in dev._discover_projects(dev.REPO_ROOT)
                    if p.target == "linux"]
        self.assertGreater(len(projects), 1)
        for project in projects:
            cmake = (project.directory / "CMakeLists.txt").read_text()
            with self.subTest(project=project.name):
                self.assertIn("cmake/asan.cmake", cmake)
                self.assertIn("thermo_enable_asan()", cmake)

    def test_chip_projects_do_not_enable_asan(self):
        for project in dev._discover_projects(dev.REPO_ROOT):
            if project.target == "linux":
                continue
            cmake = (project.directory / "CMakeLists.txt").read_text()
            with self.subTest(project=project.name):
                self.assertNotIn("asan", cmake)

    def test_helper_instruments_only_our_targets_with_debug_symbols(self):
        helper = (dev.REPO_ROOT / "cmake" / "asan.cmake").read_text()
        self.assertIn("-fsanitize=address", helper)
        self.assertIn("-fno-omit-frame-pointer", helper)
        self.assertIn("-g", helper)
        self.assertIn("thermo_own_component_targets(targets)", helper)
        self.assertIn("CONFIG_IDF_TARGET_LINUX", helper)

    def test_helper_skips_instrumentation_for_the_analyzer_gate(self):
        # The analyzer and the runtime sanitizers are separate gates; neither
        # helper may instrument a translation unit that -fanalyzer reads.
        helper = (dev.REPO_ROOT / "cmake" / "asan.cmake").read_text()
        self.assertIn("THERMO_GCC_ANALYZER", helper)

    def test_compose_sets_fatal_asan_runtime_options(self):
        options = _compose_dev_environment().get("ASAN_OPTIONS", "")
        options = options.strip('"')
        self.assertIn("halt_on_error=1", options)
        self.assertIn("abort_on_error=1", options)
        self.assertIn("print_stacktrace=1", options)


class SshMountTests(unittest.TestCase):
    """The host's `~/.ssh` is shared with the container, read-only.

    `git push` over SSH needs the host's private key and a matching
    `known_hosts`. Mounting the directory (rather than copying keys into the
    image) means the key never leaves the host filesystem and there is nothing
    per-developer to keep out of the image.

    Read-only is deliberate: the container can authenticate but cannot modify
    or delete the host's private keys, nor rewrite `known_hosts`. The cost is
    that a host key missing from the host's `known_hosts` cannot be added from
    inside the container.

    Like `~/.ssh`, the target is duplicated because the container's HOME
    is uid-dependent (see ContainerUserTests).
    """

    def _mounts(self) -> dict[str, tuple[str, str]]:
        """The `~/.ssh` bind mounts, keyed by target."""
        return {
            target: mount
            for target, mount in _compose_home_bind_mounts().items()
            if target.endswith("/.ssh")
        }

    def test_host_ssh_dir_is_mounted_at_both_possible_homes(self):
        # Both the image user's home and the HOME `dev.py` pins for any other
        # uid, so `~/.ssh` resolves to the host directory either way.
        self.assertIn("/home/dev/.ssh", self._mounts())
        self.assertIn("/tmp/.ssh", self._mounts())

    def test_ssh_mount_is_read_only(self):
        # The private key must be usable but not mutable from the container.
        modes = {mode for _, mode in self._mounts().values()}
        self.assertEqual(modes, {"ro"}, self._mounts())

    def test_ssh_mount_comes_from_the_host_home(self):
        # Not a named volume and not baked into the image: every source must be
        # the host's `$HOME/.ssh`, with `:?` so an unset HOME fails loudly.
        mounts = self._mounts()
        self.assertEqual(len(mounts), 2, mounts)
        for source, _ in mounts.values():
            self.assertTrue(source.startswith("${HOME:?"), source)
            self.assertTrue(source.endswith("/.ssh"), source)

    def test_image_creates_the_ssh_mount_points(self):
        # A bind mount needs a destination. Both are created 0700 and owned by
        # the container user, which is what ssh requires before it will use a
        # key (the read-only host mount carries the host's own modes).
        dockerfile = (dev.REPO_ROOT / "docker" / "Dockerfile").read_text()
        self.assertIn('"/home/${USERNAME}/.ssh"', dockerfile)
        self.assertIn("install -d -m 700", dockerfile)
        self.assertIn("/tmp/.ssh", dockerfile)


class GhCliMountTests(unittest.TestCase):
    """The host's `~/.config/gh` is shared with the container, read/write.

    `gh` is an API client, so the host's `~/.ssh` does not log it in: its
    commands (pr, release, api, issue, ...) call the GitHub REST API with an
    OAuth token or a PAT, which `gh` reads from `$HOME/.config/gh` or from
    `GH_TOKEN` / `GITHUB_TOKEN`.

    Two independent paths are provided on purpose:

    * the environment passthrough below is the recommended one — `GH_TOKEN`
      takes precedence over any stored credential, and it works even when the
      host keeps its token in a desktop keyring the container cannot reach;
    * the bind mount covers the case where `gh auth login` stored the token in
      `hosts.yml`, and it needs no token in the environment at all.

    Read/write (unlike `~/.ssh`) so that `gh auth login` inside the container
    persists to the host, which is what makes the two logins one.
    """

    def _mounts(self) -> dict[str, tuple[str, str]]:
        """The `~/.config/gh` bind mounts, keyed by target."""
        return {
            target: mount
            for target, mount in _compose_home_bind_mounts().items()
            if target.endswith("/.config/gh")
        }

    def test_host_gh_config_is_mounted_at_both_possible_homes(self):
        # Both the image user's home and the HOME `dev.py` pins for any other
        # uid, so `gh` finds its state whichever uid the container runs as.
        self.assertIn("/home/dev/.config/gh", self._mounts())
        self.assertIn("/tmp/.config/gh", self._mounts())

    def test_gh_mount_is_read_write(self):
        # `gh auth login` in the container must persist back to the host, so
        # unlike `~/.ssh` this mount cannot be read-only.
        modes = {mode for _, mode in self._mounts().values()}
        self.assertEqual(modes, {"rw"}, self._mounts())

    def test_gh_mount_comes_from_the_host_home(self):
        # Not a named volume and not baked into the image. `${HOME:?...}`
        # fails the run loudly rather than mounting `/.config/gh` when the host
        # HOME is unset.
        mounts = self._mounts()
        self.assertEqual(len(mounts), 2, mounts)
        for source, _ in mounts.values():
            self.assertTrue(source.startswith("${HOME:?"), source)
            self.assertTrue(source.endswith("/.config/gh"), source)

    def test_image_creates_the_gh_mount_points(self):
        # A bind mount needs a destination owned by the container user, or
        # Docker creates it as root and `gh` cannot write to it without the
        # mount.
        dockerfile = (dev.REPO_ROOT / "docker" / "Dockerfile").read_text()
        self.assertIn('"/home/${USERNAME}/.config/gh"', dockerfile)
        self.assertIn("/tmp/.config/gh", dockerfile)

    def test_other_uids_home_is_world_writable(self):
        # `dev.py` gives every uid but the image's 1000 a HOME of /tmp, and
        # this mount is skipped whenever the host has no `gh` login. A 0700
        # /tmp/.config/gh owned by uid 1000 makes gh die with
        # "failed to read configuration: ... permission denied" for those
        # uids, instead of the intended "You are not logged into any GitHub
        # hosts" (which is what a bare `docker run -u 1234` showed).
        dockerfile = (dev.REPO_ROOT / "docker" / "Dockerfile").read_text()
        install = dockerfile.index("install -d -m 700")
        [chmod_line] = [
            line
            for line in dockerfile[:install].splitlines()
            if line.strip().startswith("&& chmod 1777")
        ]
        self.assertIn("/tmp/.config/gh", chmod_line)

    def test_token_is_passed_through_from_the_host_environment(self):
        # The recommended path. A null value in the compose `environment:`
        # mapping means "take it from the host env", so the token is never
        # written into the committed file and an unset variable stays unset
        # (rather than becoming an empty string gh would read as a credential).
        service = _compose_dev_environment()
        for name in ("GH_TOKEN", "GITHUB_TOKEN"):
            self.assertIn(name, service, service)
            self.assertIsNone(service[name], f"{name} must not be hardcoded")


class HomeConfigDirectoryTests(unittest.TestCase):
    """`$HOME/.config` is writable by the user the container runs as.

    CLion's remote backend is installed by the Toolbox agent as the container
    user, and the agent creates `$HOME/.config/JetBrains`. `install -d` applies
    `-o`/`-g`/`-m` to its last argument only, so creating `.../.config/gh`
    left `.config` owned by root and the backend install failed with
    "failed to create directory: /home/dev/.config/JetBrains".
    """

    def _dockerfile(self) -> str:
        return (dev.REPO_ROOT / "docker" / "Dockerfile").read_text()

    def test_image_creates_home_config_for_the_container_user(self):
        dockerfile = self._dockerfile()
        self.assertIn('-m 755 -o "${UID}" -g "${GID}"', dockerfile)
        self.assertIn('"/home/${USERNAME}/.config"', dockerfile)

    def test_tmp_config_is_writable_by_other_uids(self):
        # `dev.py` gives every uid but the image's 1000 HOME=/tmp, and CLion's
        # backend must be installable under that HOME too.
        self.assertIn(
            "install -d -m 1777 /tmp/.config",
            self._dockerfile(),
        )


class CommandRegistryTests(unittest.TestCase):
    """The `COMMANDS` table and the argparse wiring stay in sync."""

    def test_self_check_is_registered(self):
        self.assertIn("self-check", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["self-check"], dev.cmd_self_check)

    def test_qc_is_registered(self):
        self.assertIn("qc", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["qc"], dev.cmd_qc)

    def test_clion_build_is_registered(self):
        self.assertIn("clion-build", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["clion-build"], dev.cmd_clion_build)

    def test_git_remove_stale_branches_is_registered(self):
        self.assertIn("git", dev.COMMANDS)
        self.assertIs(
            dev.COMMANDS["git"], dev.cmd_git_remove_stale_branches
        )

    def test_git_phrase_wires_the_leaf_handler(self):
        args = dev._build_parser().parse_args(
            ["git", "remove", "stale", "branches"]
        )
        self.assertIs(args.handler, dev.cmd_git_remove_stale_branches)

    def test_git_ship_is_wired(self):
        args = dev._build_parser().parse_args(["git", "ship"])
        self.assertIs(args.handler, dev.cmd_git_ship)

    def test_discovery_finds_every_host_suite_in_layer_order(self):
        # Discovery, not a table, decides which suites exist; the esp_timer
        # host suite used to be built but never run by `test`.
        projects = dev._host_test_projects_under(dev.REPO_ROOT)
        self.assertEqual(
            [
                project.directory.relative_to(dev.REPO_ROOT).as_posix()
                for project in projects
            ],
            [
                "unit-tests/esp-idf-stability",
                "components/hal/tests/test-hal-stub",
                "components/hal/tests/esp_timer/stub",
                dev.UNIT_TESTS_LINUX_DIR,
            ],
        )
        for project in projects:
            with self.subTest(project=project.directory):
                self.assertEqual(project.target, "linux")
                self.assertTrue(
                    dev.TEST_PROJECT_DIRS.intersection(
                        project.directory.relative_to(dev.REPO_ROOT).parts
                    )
                )

    def test_complete_skips_itself(self):
        # The internal `complete` helper must not advertise itself.
        old = sys.argv
        try:
            sys.argv = ["dev.py", "complete", ""]
            buf = io.StringIO()
            with redirect_stdout(buf):
                dev.cmd_complete()
        finally:
            sys.argv = old
        names = buf.getvalue().split()
        self.assertNotIn("complete", names)
        self.assertIn("self-check", names)

    def _complete(self, *words):
        old = sys.argv
        try:
            sys.argv = ["dev.py", "complete", *words]
            buf = io.StringIO()
            with redirect_stdout(buf):
                dev.cmd_complete()
        finally:
            sys.argv = old
        return buf.getvalue().split()

    def test_complete_walks_the_git_phrase(self):
        self.assertEqual(self._complete("git", ""), ["remove", "ship"])
        self.assertEqual(self._complete("git", "re"), ["remove"])
        self.assertEqual(
            self._complete("git", "remove", ""), ["stale"]
        )
        self.assertEqual(
            self._complete("git", "remove", "stale", ""), ["branches"]
        )
        self.assertEqual(
            self._complete("git", "remove", "stale", "br"), ["branches"]
        )

    def test_complete_stops_at_an_unknown_path(self):
        self.assertEqual(self._complete("git", "unknown", ""), [])

    def test_clean_is_registered(self):
        self.assertIn("clean", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["clean"], dev.cmd_clean)

    def test_every_registered_command_has_a_docstring(self):
        # argparse uses the first docstring line as the command's help text.
        for name, handler in dev.COMMANDS.items():
            if name == "complete":
                continue
            self.assertTrue(
                (handler.__doc__ or "").strip(),
                f"command {name!r} has no docstring",
            )


class CleanCommandTests(unittest.TestCase):
    """`clean` removes ignored build products without touching source."""

    def setUp(self):
        self.calls = []
        self.hops = []
        self._original_run = dev.run
        self._original_change_to_container = dev.change_to_container

        def fake_run(cmd, cwd=dev.REPO_ROOT):
            self.calls.append(list(cmd))
            return 0

        def fake_change_to_container(trailing=None):
            self.hops.append(trailing)

        dev.run = fake_run
        dev.change_to_container = fake_change_to_container

    def tearDown(self):
        dev.run = self._original_run
        dev.change_to_container = self._original_change_to_container

    def test_default_cleans_the_repository_root(self):
        self.assertEqual(dev.cmd_clean([]), 0)
        self.assertEqual(self.hops, [["clean", "/project"]])
        self.assertEqual(
            self.calls,
            [[
                "git", "clean", "-fdX",
                "-e", ".clion/compile_commands.json",
                "-e", ".idea/cmake.xml",
                "-e", ".idea/runConfigurations/",
                "-e", ".idea/esp32_sensors.iml",
                "--", ".",
            ]],
        )

    def test_cleans_the_selected_directory(self):
        directory = dev.REPO_ROOT / "mcgowan"
        self.assertEqual(dev.cmd_clean([str(directory)]), 0)
        self.assertEqual(self.hops, [["clean", "/project/mcgowan"]])
        self.assertEqual(
            self.calls,
            [[
                "git", "clean", "-fdX",
                "-e", ".clion/compile_commands.json",
                "-e", ".idea/cmake.xml",
                "-e", ".idea/runConfigurations/",
                "-e", ".idea/esp32_sensors.iml",
                "--", "mcgowan",
            ]],
        )

    def test_cleans_a_selected_file(self):
        source = dev.REPO_ROOT / "mcgowan" / "sdkconfig.defaults"
        self.assertEqual(dev.cmd_clean([str(source)]), 0)
        self.assertEqual(
            self.hops,
            [["clean", "/project/mcgowan/sdkconfig.defaults"]],
        )
        self.assertEqual(
            self.calls,
            [[
                "git", "clean", "-fdX",
                "-e", ".clion/compile_commands.json",
                "-e", ".idea/cmake.xml",
                "-e", ".idea/runConfigurations/",
                "-e", ".idea/esp32_sensors.iml",
                "--", "mcgowan/sdkconfig.defaults",
            ]],
        )

    def test_preserves_clion_generated_files(self):
        for path in (
            ".clion/compile_commands.json",
            ".idea/cmake.xml",
            ".idea/runConfigurations/",
            ".idea/esp32_sensors.iml",
        ):
            with self.subTest(path=path):
                self.assertIn(path, dev.CLEAN_EXCLUDES)

    def test_rejects_a_path_outside_the_repository(self):
        err = io.StringIO()
        with redirect_stderr(err):
            rc = dev.cmd_clean(["/etc"])
        self.assertEqual(rc, 1)
        self.assertEqual(self.calls, [])
        self.assertIn("outside the repository", err.getvalue())


class StabilityVersionTests(unittest.TestCase):
    """The ESP-IDF stability suite's version gate."""

    def test_a_matching_version_is_not_due(self):
        self.assertFalse(dev._stability_is_due("v1", "v1"))

    def test_a_different_version_is_due(self):
        self.assertTrue(dev._stability_is_due("v2", "v1"))

    def test_an_unknown_current_version_is_due(self):
        self.assertTrue(dev._stability_is_due(None, "v1"))

    def test_a_missing_record_is_due(self):
        self.assertTrue(dev._stability_is_due("v1", None))

    def test_recorded_version_is_trimmed_and_read(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            suite = root / dev.ESP_IDF_STABILITY_DIR
            suite.mkdir(parents=True)
            (suite / dev.ESP_IDF_STABILITY_VERSION_FILE).write_text(
                " v1 \n", encoding="utf-8"
            )
            self.assertEqual(dev._recorded_idf_version(root), "v1")

    def test_a_missing_record_reads_as_none(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertIsNone(dev._recorded_idf_version(Path(tmp)))

    def test_naming_the_suite_forces_it_on_a_matching_version(self):
        with (
            mock.patch.object(
                dev, "_current_idf_version", return_value="v1"
            ),
            mock.patch.object(
                dev, "_recorded_idf_version", return_value="v1"
            ),
        ):
            self.assertTrue(
                dev._stability_suite_enabled(
                    [dev.REPO_ROOT / dev.ESP_IDF_STABILITY_DIR]
                )
            )
            self.assertFalse(
                dev._stability_suite_enabled([dev.REPO_ROOT])
            )

    def test_a_version_change_keeps_the_suite_in_the_root_build(self):
        with (
            mock.patch.object(
                dev, "_current_idf_version", return_value="v2"
            ),
            mock.patch.object(
                dev, "_recorded_idf_version", return_value="v1"
            ),
        ):
            self.assertIn(
                dev.ESP_IDF_STABILITY_SUBPROJECT,
                dev._active_subprojects(),
            )

    def test_a_matching_version_drops_the_suite_from_the_root_build(self):
        with (
            mock.patch.object(
                dev, "_current_idf_version", return_value="v1"
            ),
            mock.patch.object(
                dev, "_recorded_idf_version", return_value="v1"
            ),
        ):
            self.assertNotIn(
                dev.ESP_IDF_STABILITY_SUBPROJECT,
                dev._active_subprojects(),
            )


class HostTestCommandTests(unittest.TestCase):
    """`test-linux` builds and runs every host suite it discovers.

    Each suite is a `linux`-target ESP-IDF project under a `tests/` directory;
    a new suite needs no entry in `dev.py`. A directory argument narrows the
    run to the suites in or under it.
    """

    def setUp(self):
        # Record the commands `run()` would execute instead of executing them.
        # The suites below are treated as fresh trees unless a test says
        # otherwise; a real checked-out build tree may already be configured.
        patcher = mock.patch.object(
            dev, "_needs_set_target", return_value=True
        )
        patcher.start()
        self.addCleanup(patcher.stop)
        # The version gate is exercised by StabilityVersionTests; the command
        # tests below describe a run with the suite enabled.
        patcher = mock.patch.object(
            dev, "_stability_suite_enabled", return_value=True
        )
        patcher.start()
        self.addCleanup(patcher.stop)
        self.calls = []
        self._original_run = dev.run
        self._original_change_to_container = dev.change_to_container
        self.hops = []

        def fake_run(cmd, cwd=dev.REPO_ROOT):
            self.calls.append(list(cmd))
            return 0

        def fake_change_to_container(trailing=None):
            # The real one re-execs `sys.argv` under `docker compose` and then
            # `sys.exit()`s, so it would never return here. Record the hop
            # instead and let the command under test run its own body.
            self.hops.append(trailing)

        dev.run = fake_run
        dev.change_to_container = fake_change_to_container

    def tearDown(self):
        dev.run = self._original_run
        dev.change_to_container = self._original_change_to_container

    def _suite_calls(self, directory, elf):
        return [
            dev._idf(directory, dev.TEST_BUILD_DIR, "--preview",
                     "set-target", "linux"),
            dev._idf(directory, dev.TEST_BUILD_DIR, "build"),
            [f"./{directory}/{dev.TEST_BUILD_DIR}/{elf}"],
        ]

    def test_only_the_aggregate_commands_are_registered(self):
        for name, handler in (
            ("test-linux", dev.cmd_test_linux),
            ("test-esp32", dev.cmd_test_esp32),
        ):
            with self.subTest(command=name):
                self.assertIn(name, dev.COMMANDS)
                self.assertIs(dev.COMMANDS[name], handler)
        # The per-suite commands are gone: a directory selects them now.
        for removed in (
            "test",
            "test-utility",
            "test-hal-stub",
            "test-logic",
            "test-espidf-cpp-linux",
            "test-simulator",
            "test-esp-timer-stub",
            "test-esp32-timer",
        ):
            with self.subTest(removed=removed):
                self.assertNotIn(removed, dev.COMMANDS)

    def test_every_test_command_hops_into_the_container(self):
        # `idf.py` only exists inside the dev image, so each command must hand
        # off to it exactly once (`_run_suites` itself never hops).
        for handler in (dev.cmd_test_linux, dev.cmd_test_esp32):
            with self.subTest(command=handler.__name__):
                self.hops = []
                handler()
                self.assertEqual(len(self.hops), 1)

    def test_linux_runs_every_discovered_suite_in_layer_order(self):
        # Discovery, not a table, decides what CI runs: the esp_timer host
        # suite used to be built but never run by the aggregate.
        self.assertEqual(dev.cmd_test_linux(), 0)
        expected = []
        for relative in (
            dev.ESP_IDF_STABILITY_DIR,
            dev.HAL_STUB_TEST_DIR,
            dev.ESP_TIMER_STUB_DIR,
            dev.UNIT_TESTS_LINUX_DIR,
        ):
            project = dev._project_at(dev.REPO_ROOT / relative)
            self.assertIsNotNone(project, relative)
            expected.append(
                f"./{relative}/{dev.TEST_BUILD_DIR}/{project.name}.elf"
            )
        executed = [
            cmd[-1] for cmd in self.calls if cmd[-1].endswith(".elf")
        ]
        self.assertEqual(executed, expected)

    def test_a_matching_idf_version_skips_the_stability_suite(self):
        with mock.patch.object(
            dev, "_stability_suite_enabled", return_value=False
        ):
            self.assertEqual(dev.cmd_test_linux(), 0)
        executed = [
            cmd[-1] for cmd in self.calls if cmd[-1].endswith(".elf")
        ]
        self.assertNotIn(
            f"./{dev.ESP_IDF_STABILITY_DIR}/{dev.TEST_BUILD_DIR}/"
            "esp-idf-stability.elf",
            executed,
        )
        self.assertIn(
            f"./{dev.HAL_STUB_TEST_DIR}/{dev.TEST_BUILD_DIR}/"
            "esp32_sensors_hal_stub_tests.elf",
            executed,
        )

    def test_a_configured_suite_is_built_without_set_target(self):
        # `set-target` wipes ninja's dependency log; on a repeat run it must
        # not appear in the command sequence at all.
        dev._needs_set_target.return_value = False
        hal_stub = str(dev.REPO_ROOT / "components" / "hal" / "tests"
                       / "test-hal-stub")
        self.assertEqual(dev.cmd_test_linux([hal_stub]), 0)
        self.assertEqual(
            self.calls,
            [
                dev._idf(dev.HAL_STUB_TEST_DIR, dev.TEST_BUILD_DIR, "build"),
                [f"./{dev.HAL_STUB_TEST_DIR}/{dev.TEST_BUILD_DIR}/"
                 "esp32_sensors_hal_stub_tests.elf"],
            ],
        )

    def test_linux_with_a_directory_runs_only_that_tree(self):
        hal_stub = str(dev.REPO_ROOT / "components" / "hal" / "tests"
                       / "test-hal-stub")
        self.assertEqual(dev.cmd_test_linux([hal_stub]), 0)
        self.assertEqual(
            self.calls,
            self._suite_calls(
                dev.HAL_STUB_TEST_DIR,
                "esp32_sensors_hal_stub_tests.elf",
            ),
        )

    def test_linux_starts_from_the_caller_directory(self):
        # The hop runs in /project, so the caller's directory has to be
        # resolved before it (see `_start_directory`).
        hal_stub = (dev.REPO_ROOT / "components" / "hal" / "tests"
                    / "test-hal-stub")
        with mock.patch.object(
            dev, "_start_directory", return_value=hal_stub
        ):
            self.assertEqual(dev.cmd_test_linux(), 0)
        self.assertEqual(
            self.hops, [["test-linux", "/project/components/hal/tests/"
                         "test-hal-stub"]]
        )
        self.assertEqual(
            self.calls,
            self._suite_calls(
                dev.HAL_STUB_TEST_DIR,
                "esp32_sensors_hal_stub_tests.elf",
            ),
        )

    def test_linux_climbs_from_a_directory_without_suites(self):
        # The firmware holds no host suite, so the command cannot run there:
        # it reports that and runs the suites of the parent (the root), which
        # finds every suite -- the same set the no-argument form runs.
        mcgowan = str(dev.REPO_ROOT / "mcgowan")
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertEqual(dev.cmd_test_linux([mcgowan]), 0)
        self.assertIn("No host (`linux`) test projects", err.getvalue())
        self.assertIn("using its parent", err.getvalue())
        executed = [
            cmd[-1] for cmd in self.calls if cmd[-1].endswith(".elf")
        ]
        self.assertEqual(
            executed,
            [
                f"./{dev._repo_relative(project.directory)}/"
                f"{dev.TEST_BUILD_DIR}/{project.name}.elf"
                for project in dev._host_test_projects_under(dev.REPO_ROOT)
            ],
        )

    def test_a_failing_suite_stops_the_run_and_fails_the_command(self):
        # A red suite (here: the first ELF to run) must fail `test-linux`, not
        # be swallowed while the later suites are run anyway.
        first = dev._host_test_projects_under(dev.REPO_ROOT)[0]
        failing = (
            f"./{dev._repo_relative(first.directory)}/"
            f"{dev.TEST_BUILD_DIR}/{first.name}.elf"
        )

        def fake_run(cmd, cwd=dev.REPO_ROOT):
            self.calls.append(list(cmd))
            return 3 if list(cmd) == [failing] else 0

        dev.run = fake_run
        self.assertEqual(dev.cmd_test_linux(), 1)
        executed = [cmd[-1] for cmd in self.calls if cmd[-1].endswith(".elf")]
        self.assertEqual(executed, [failing])

    def test_a_host_application_is_not_run_as_a_suite(self):
        # `donny` targets `linux` but is an application (app_main spins
        # forever), so discovery must exclude it.
        directories = {
            project.directory
            for project in dev._host_test_projects_under(dev.REPO_ROOT)
        }
        self.assertNotIn(dev.REPO_ROOT / dev.DONNY_DIR, directories)

    def test_every_discovered_suite_is_a_linux_test_project(self):
        for project in dev._host_test_projects_under(dev.REPO_ROOT):
            with self.subTest(project=project.directory):
                self.assertEqual(project.target, "linux")
                self.assertTrue(
                    dev.TEST_PROJECT_DIRS.intersection(
                        project.directory.relative_to(dev.REPO_ROOT).parts
                    )
                )


class OnTargetTestCommandTests(unittest.TestCase):
    """`test-esp32` discovers on-target tests and runs their drivers."""

    def setUp(self):
        self.calls = []
        self.hops = []
        self._original_run = dev.run
        self._original_change_to_container = dev.change_to_container
        self._original_ensure_submodules = dev._ensure_submodules

        def fake_run(cmd, cwd=dev.REPO_ROOT):
            self.calls.append(list(cmd))
            return 0

        def fake_change_to_container(trailing=None):
            self.hops.append(trailing)

        dev.run = fake_run
        dev.change_to_container = fake_change_to_container
        dev._ensure_submodules = lambda: 0

    def tearDown(self):
        dev.run = self._original_run
        dev.change_to_container = self._original_change_to_container
        dev._ensure_submodules = self._original_ensure_submodules

    def test_registered(self):
        self.assertIn("test-esp32", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["test-esp32"], dev.cmd_test_esp32)

    def test_builds_every_on_target_project_then_runs_its_driver(self):
        self.assertEqual(dev.cmd_test_esp32(), 0)
        projects = dev._on_target_projects([dev.REPO_ROOT])
        self.assertTrue(projects)
        expected = []
        for project in projects:
            relative = dev._repo_relative(project.directory)
            expected.extend(
                [
                    dev._idf(
                        relative,
                        dev.FW_BUILD_DIR,
                        "-DTHERMO_GCC_ANALYZER=OFF",
                        "build",
                    ),
                    [
                        sys.executable,
                        str(project.directory / "test.py"),
                    ],
                ]
            )
        self.assertEqual(self.calls, expected)
        self.assertEqual(self.hops, [["test-esp32", "/project"]])

    def test_esp32_climbs_from_a_directory_without_on_target_tests(self):
        # `components/utility` holds only a linux suite, so the command
        # cannot run there and climbs to `components`, which does hold the
        # on-target board suite.
        utility = str(dev.REPO_ROOT / "components" / "utility")
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertEqual(dev.cmd_test_esp32([utility]), 0)
        self.assertIn(
            "No on-target (`esp32`) test projects", err.getvalue()
        )
        self.assertIn("using its parent", err.getvalue())
        board = dev._on_target_test_projects_under(
            dev.REPO_ROOT / "components"
        )
        self.assertEqual(len(self.calls), len(board) * 2)

    def test_a_project_without_a_driver_fails(self):
        project = dev.Project(
            dev.REPO_ROOT / "no-driver", "no-driver", "esp32s3"
        )
        with (
            mock.patch.object(
                dev, "_on_target_projects", return_value=[project]
            ),
            mock.patch.object(dev, "_ensure_submodules", return_value=0),
        ):
            err = io.StringIO()
            with redirect_stderr(err):
                self.assertEqual(dev.cmd_test_esp32(), 1)
        self.assertIn("has no test.py driver", err.getvalue())
        self.assertEqual(self.calls, [])


class GitHooksInstallationTests(unittest.TestCase):
    """`install-hooks` invariants: the tracked hook is present and active.

    These guard the bug where `install-hooks` reported success (because it
    only set `core.hooksPath`) while the hook file itself was missing, so
    commit-time checks were silently skipped.
    """

    GITHOOKS_DIR = Path(".githooks")
    HOOK_NAME = "pre-commit"

    def _git(self, *args):
        """Run git in the repo root and return stdout (text)."""
        proc = subprocess.run(
            ("git", *args),
            cwd=dev.REPO_ROOT,
            capture_output=True,
            text=True,
            check=True,
        )
        return proc.stdout

    def _get_hooks_path(self):
        """Return `core.hooksPath`, or None when it is unset.

        `git config --get` exits non-zero when the key is unset (e.g. on a
        fresh CI checkout that never ran `install-hooks`), so we tolerate that
        rather than letting `check=True` raise.
        """
        proc = subprocess.run(
            ("git", "config", "--get", "core.hooksPath"),
            cwd=dev.REPO_ROOT,
            capture_output=True,
            text=True,
        )
        if proc.returncode != 0:
            return None
        return proc.stdout.strip()

    def _set_hooks_path(self, value):
        """Set or unset `core.hooksPath` (value=None unsets it)."""
        if value is None:
            subprocess.run(
                ("git", "config", "--unset", "core.hooksPath"),
                cwd=dev.REPO_ROOT,
                capture_output=True,
                text=True,
            )
        else:
            subprocess.run(
                ("git", "config", "core.hooksPath", value),
                cwd=dev.REPO_ROOT,
                capture_output=True,
                text=True,
                check=True,
            )

    def test_install_hooks_sets_core_hooks_path(self):
        # `install-hooks` must point git at the version-controlled hooks dir.
        # Run the real command and restore the prior config afterwards so the
        # test does not depend on (or permanently change) the local clone.
        original = self._get_hooks_path()
        try:
            rc = dev.cmd_install_hooks()
            self.assertEqual(rc, 0)
            self.assertEqual(self._get_hooks_path(), str(self.GITHOOKS_DIR))
        finally:
            self._set_hooks_path(original)


class TidyCompileArgumentsTests(unittest.TestCase):
    """`_tidy_compile_arguments` launders a GCC command line for clang.

    The ESP-IDF compile database records Xtensa GCC command lines, which the
    Espressif clang driver rejects (or warns about, and the gate promotes
    warnings to errors). These tests pin what is dropped and — just as
    important — what must survive.
    """

    def test_drops_the_compiler_from_argv_zero(self):
        args = dev._tidy_compile_arguments(["gcc", "-DFOO=1", "a.cpp"])
        self.assertEqual(args, ["-DFOO=1", "a.cpp"])

    def test_keeps_the_source_file(self):
        # clang derives the compilation job from the input file: without it the
        # driver reports "no input files" and every translation unit fails.
        args = dev._tidy_compile_arguments(["gcc", "-c", "a.cpp"])
        self.assertEqual(args, ["a.cpp"])

    def test_drops_gcc_only_codegen_flags(self):
        args = dev._tidy_compile_arguments([
            "gcc",
            "-mlongcalls",
            "-mno-target-align",
            "-fstrict-volatile-bitfields",
            "-fno-tree-switch-conversion",
            "-fno-jump-tables",
            "-fno-shrink-wrap",
            "-freorder-blocks",
            "-fno-test-coverage",
            "-std=gnu++26",
            "a.cpp",
        ])
        self.assertEqual(args, ["-std=gnu++26", "a.cpp"])

    def test_drops_prefix_flags(self):
        args = dev._tidy_compile_arguments([
            "gcc",
            "-specs=/opt/esp/idf/tools/esp32s3/specs",
            "-fmacro-prefix-map=/project/=",
            "-fdebug-prefix-map=/project/=/",
            "-ffile-prefix-map=/project/=/",
            "-fdiagnostics-color=always",
            "-DFOO=1",
            "a.cpp",
        ])
        self.assertEqual(args, ["-DFOO=1", "a.cpp"])

    def test_drops_gcc_analyzer_flags(self):
        # `-fanalyzer` and its `-Wno-error=` / `-Wno-` companions are GCC-only;
        # clang, which clang-tidy drives, has no such options.
        args = dev._tidy_compile_arguments([
            "gcc",
            "-fanalyzer",
            "-Wno-error=analyzer-use-of-uninitialized-value",
            "-Wno-analyzer-malloc-leak",
            "-DFOO=1",
            "a.cpp",
        ])
        self.assertEqual(args, ["-DFOO=1", "a.cpp"])

    def test_drops_value_taking_flags_with_their_value(self):
        args = dev._tidy_compile_arguments([
            "gcc",
            "-o",
            "a.cpp.obj",
            "-MF",
            "a.cpp.d",
            "-MT",
            "a.cpp.obj",
            "-MQ",
            "a.cpp.obj",
            "-DFOO=1",
            "a.cpp",
        ])
        self.assertEqual(args, ["-DFOO=1", "a.cpp"])

    def test_keeps_defines_and_include_paths(self):
        args = dev._tidy_compile_arguments([
            "gcc",
            "-DTHERMO_X=1",
            "-I/project/components/logic/liblogic/include",
            "-isystem/opt/esp/idf/components/esp_common/include",
            "a.cpp",
        ])
        self.assertEqual(
            args,
            [
                "-DTHERMO_X=1",
                "-I/project/components/logic/liblogic/include",
                "-isystem/opt/esp/idf/components/esp_common/include",
                "a.cpp",
            ],
        )


class TidyUnitSelectionTests(unittest.TestCase):
    """`_unique_tidy_units` picks one entry per C++ source in the repo."""

    ROOT = Path("/project")

    def _entry(self, path, directory="/project/mcgowan/build_esp32s3"):
        return {
            "directory": directory,
            "file": path,
            "arguments": ["gcc", "-c", path],
        }

    def _units(self, entries):
        return dev._unique_tidy_units(entries, root=self.ROOT)

    def test_keeps_cpp_sources_in_the_repository(self):
        entry = self._entry("/project/mcgowan/src/main.cpp")
        self.assertEqual(self._units([entry]), [entry])

    def test_skips_non_cpp_sources(self):
        entries = [
            self._entry("/project/mcgowan/src/main.c"),
            self._entry("/project/mcgowan/src/boot.S"),
        ]
        self.assertEqual(self._units(entries), [])

    def test_skips_sources_outside_the_repository(self):
        # ESP-IDF's own components and the generated project_elf_src file are
        # in the database but are not ours to analyze.
        entries = [
            self._entry("/opt/esp/idf/components/esp_common/src/foo.cpp"),
            self._entry(
                "/project/mcgowan/build_esp32s3/project_elf_src_esp32s3.c"
            ),
        ]
        self.assertEqual(self._units(entries), [])

    def test_duplicate_sources_are_analyzed_once(self):
        # A shared component is compiled by several subprojects.
        first = self._entry(
            "/project/components/logic/liblogic/src/payload.cpp"
        )
        second = self._entry(
            "/project/components/logic/liblogic/src/payload.cpp",
            directory="/project/test/build_linux",
        )
        self.assertEqual(self._units([first, second]), [first])

    def test_first_occurrence_wins(self):
        # Projects are seeded firmware-first, so the chip build's flags decide.
        firmware = self._entry(
            "/project/components/logic/liblogic/src/payload.cpp"
        )
        host = self._entry(
            "/project/components/logic/liblogic/src/payload.cpp",
            directory="/project/test/build_linux",
        )
        self.assertEqual(self._units([firmware, host])[0], firmware)
        self.assertEqual(self._units([host, firmware])[0], host)

    def test_entry_with_command_instead_of_arguments_is_supported(self):
        # The compilation database allows `command` instead of `arguments`.
        entry = {
            "directory": "/project/mcgowan/build_esp32s3",
            "command": "gcc -DFOO=1 -c /project/mcgowan/src/main.cpp",
            "file": "/project/mcgowan/src/main.cpp",
        }
        self.assertEqual(self._units([entry]), [entry])


class TidyConfigurationTests(unittest.TestCase):
    """clang-tidy configuration that the CI and commit gates depend on."""

    def test_discovery_covers_every_buildable_project(self):
        # Every discovered project is analyzable; a project that discovery
        # misses silently weakens the gate.
        self.assertEqual(
            len(dev._discover_projects(dev.REPO_ROOT)), 11
        )

    def test_every_discovered_project_has_a_target(self):
        for project in dev._discover_projects(dev.REPO_ROOT):
            with self.subTest(project=project.directory):
                self.assertIn(project.target, ("linux", "esp32s3"))

    def test_header_filter_covers_our_sources_and_excludes_vendored_code(self):
        # The filter is anchored at the repository root, which is `/project`
        # inside the container and the checkout path on the host.
        root = str(dev.REPO_ROOT)
        pattern = re.compile(dev._tidy_header_filter())
        for path in (
            f"{root}/mcgowan/src/include/battery_monitor.hpp",
            f"{root}/components/logic/liblogic/include/logic/payload.hpp",
            f"{root}/components/logic/tests/liblogictestcases/"
            "test_build_json.cpp",
            f"{root}/components/espidfcpp/tests/libespidfcpptestcases/src/"
            "test_mutex.cpp",
            f"{root}/components/simulator/exe/donny/main/"
            "console_task.hpp",
        ):
            self.assertIsNotNone(pattern.match(path), path)
        for path in (
            "/opt/esp/idf/components/esp_common/include/esp_err.h",
            "/opt/esp/tools/xtensa-esp-elf/esp-15.2.0/xtensa-esp-elf/"
            "include/c++/15.2.0/string",
            # Vendored code lives outside ROOTS and is not ours to fix.
            f"{root}/third_party/json/json.hpp",
            f"{root}/scripts/dev.py",
        ):
            self.assertIsNone(pattern.match(path), path)

    def test_generated_build_headers_are_excluded(self):
        # `sdkconfig.h` is generated inside every build directory; a "fix"
        # there is lost on the next build.
        root = str(dev.REPO_ROOT)
        pattern = re.compile(dev._tidy_exclude_header_filter())
        for path in (
            f"{root}/mcgowan/build_esp32s3/config/sdkconfig.h",
            f"{root}/components/hal/tests/test-hal-stub/build_linux/"
            "config/sdkconfig.h",
            f"{root}/components/hal/tests/esp_timer/board/build_esp32s3/"
            "config/sdkconfig.h",
        ):
            self.assertIsNotNone(pattern.match(path), path)
        for path in (
            f"{root}/mcgowan/src/include/constants.hpp",
            f"{root}/components/hal/hal_stub/include/hal_stub/ntp_stub.hpp",
        ):
            self.assertIsNone(pattern.match(path), path)

    def test_command_is_registered(self):
        self.assertIn("clang-tidy", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["clang-tidy"], dev.cmd_clang_tidy)


class TidyCommandTests(unittest.TestCase):
    """`_tidy_run_command` — runner argv `cmd_clang_tidy` hands to `run()`."""

    def test_default_run_does_not_ask_for_fixes(self):
        command = dev._tidy_run_command(Path("/tmp/db"), 4)
        self.assertNotIn("-fix", command)

    def test_fix_is_forwarded_to_the_runner(self):
        command = dev._tidy_run_command(Path("/tmp/db"), 1, fix=True)
        self.assertIn("-fix", command)

    def test_analysis_flags_and_build_path(self):
        command = dev._tidy_run_command(Path("/tmp/db"), 4)
        self.assertEqual(command[0], "run-clang-tidy")
        # `-p` names the directory holding the compile database, not the file.
        self.assertEqual(command[command.index("-p") + 1], "/tmp/db")
        self.assertEqual(command[command.index("-j") + 1], "4")
        self.assertEqual(
            command[command.index("-clang-tidy-binary") + 1],
            "clang-tidy",
        )
        self.assertIn("-warnings-as-errors=*", command)
        self.assertEqual(
            command[command.index("-header-filter") + 1],
            dev._tidy_header_filter(),
        )
        self.assertEqual(
            command[command.index("-exclude-header-filter") + 1],
            dev._tidy_exclude_header_filter(),
        )
        self.assertIn("-quiet", command)

    def test_no_file_arguments_are_appended(self):
        # The temporary database already holds exactly the selected units.
        command = dev._tidy_run_command(Path("/tmp/db"), 4)
        self.assertFalse(any(arg.endswith(".cpp") for arg in command))

    def test_jobs_default_to_cpu_count_capped_by_unit_count(self):
        with mock.patch.object(dev.os, "cpu_count", return_value=8):
            self.assertEqual(dev._tidy_jobs(20), 8)
            self.assertEqual(dev._tidy_jobs(3), 3)
            self.assertEqual(dev._tidy_jobs(0), 1)

    def test_jobs_fall_back_to_one_when_cpu_count_is_unknown(self):
        with mock.patch.object(dev.os, "cpu_count", return_value=None):
            self.assertEqual(dev._tidy_jobs(5), 1)

    def test_fix_mode_is_serialized(self):
        with mock.patch.object(dev.os, "cpu_count", return_value=8):
            self.assertEqual(dev._tidy_jobs(20, fix=True), 1)

    def test_cmd_clang_tidy_runs_the_parallel_runner(self):
        units = [{"file": "/project/components/a.cpp"}]
        directories = [dev.REPO_ROOT / "components"]
        with (
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(
                dev, "_escalated_scopes", return_value=directories
            ),
            mock.patch.object(dev, "_ensure_submodules", return_value=0),
            mock.patch.object(dev, "_project_at", return_value=None),
            mock.patch.object(
                dev, "_discover_tidy_databases", return_value=[]
            ),
            mock.patch.object(dev, "_tidy_units_under", return_value=units),
            mock.patch.object(dev, "_unique_tidy_units", return_value=units),
            mock.patch.object(dev, "_tidy_database"),
            mock.patch.object(dev, "_tidy_jobs", return_value=3) as jobs,
            mock.patch.object(
                dev, "_tidy_run_command", return_value=["runner"]
            ) as runner,
            mock.patch.object(dev, "run", return_value=0) as run,
        ):
            rc = dev.cmd_clang_tidy(directories)
        self.assertEqual(rc, 0)
        jobs.assert_called_once_with(1, False)
        runner.assert_called_once()
        self.assertEqual(runner.call_args.args[1:], (3, False))
        run.assert_called_once_with(["runner"], cwd=dev.REPO_ROOT)

    def test_cmd_clang_tidy_analyzes_units_in_layer_order(self):
        paths = [
            dev.REPO_ROOT / relative
            for relative in (
                "mcgowan/src/main.cpp",
                "components/logic/liblogic/src/payload.cpp",
                "components/utility/libutility/include/"
                "utility/static_vector.hpp",
            )
        ]
        units = [{"file": str(path)} for path in paths]
        directories = [dev.REPO_ROOT / "components"]
        with (
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(
                dev, "_escalated_scopes", return_value=directories
            ),
            mock.patch.object(dev, "_ensure_submodules", return_value=0),
            mock.patch.object(dev, "_project_at", return_value=None),
            mock.patch.object(
                dev, "_discover_tidy_databases", return_value=[]
            ),
            mock.patch.object(dev, "_tidy_units_under", return_value=units),
            mock.patch.object(
                dev,
                "_unique_tidy_units",
                side_effect=lambda selected, **_: selected,
            ) as unique,
            mock.patch.object(dev, "_tidy_database"),
            mock.patch.object(dev, "_tidy_jobs", return_value=1),
            mock.patch.object(
                dev, "_tidy_run_command", return_value=["runner"]
            ),
            mock.patch.object(dev, "run", return_value=0),
        ):
            self.assertEqual(dev.cmd_clang_tidy(directories), 0)
        self.assertEqual(unique.call_args.args[0], units[::-1])

    def test_cmd_clang_tidy_analyzes_a_named_file(self):
        header = (
            dev.REPO_ROOT / "components" / "espidfcpp" / "libespidfcpp"
            / "include" / "espidfcpp" / "nvs.hpp"
        )
        unit = {"file": str(header)}
        databases = [
            dev.REPO_ROOT / "build_linux" / "compile_commands.json"
        ]
        with (
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(dev, "_ensure_submodules", return_value=0),
            mock.patch.object(
                dev, "_discover_tidy_databases", return_value=databases
            ),
            mock.patch.object(
                dev, "_tidy_entry_for_file", return_value=unit
            ) as entry,
            mock.patch.object(
                dev, "_unique_tidy_units", return_value=[unit]
            ) as unique,
            mock.patch.object(dev, "_tidy_database"),
            mock.patch.object(dev, "_tidy_jobs", return_value=1),
            mock.patch.object(
                dev, "_tidy_run_command", return_value=["runner"]
            ),
            mock.patch.object(dev, "run", return_value=0),
        ):
            rc = dev.cmd_clang_tidy([header])
        self.assertEqual(rc, 0)
        entry.assert_called_once_with(header, databases)
        unique.assert_called_once_with([unit], allow_headers=True)

    def test_parser_accepts_fix_before_or_after_directories(self):
        parser = dev._build_parser()
        for argv in (
            ["clang-tidy", "--fix", "components"],
            ["clang-tidy", "components", "--fix"],
        ):
            with self.subTest(argv=argv):
                args = parser.parse_args(argv)
                self.assertTrue(args.fix)
                self.assertEqual(args.directories, ["components"])

    def test_parser_defaults_fix_to_false(self):
        args = dev._build_parser().parse_args(["clang-tidy", "components"])
        self.assertFalse(args.fix)

    def test_parser_accepts_files_and_globs(self):
        args = dev._build_parser().parse_args([
            "clang-tidy", "*/nvs.*", "components/hal"
        ])
        self.assertEqual(args.directories, ["*/nvs.*", "components/hal"])

    def test_main_resolves_and_forwards_tidy_files(self):
        prog = str(dev.REPO_ROOT / "scripts" / "dev.py")
        relative = (
            "components/espidfcpp/libespidfcpp/include/espidfcpp/nvs.hpp"
        )
        header = dev.REPO_ROOT / relative
        with (
            mock.patch.object(
                dev, "_parse_tidy_scopes", return_value=[header]
            ) as parse,
            mock.patch.object(
                dev, "cmd_clang_tidy", return_value=0
            ) as command,
        ):
            self.assertEqual(
                dev.main([prog, "clang-tidy", "--fix", str(header)]), 0
            )
        parse.assert_called_once_with([str(header)])
        command.assert_called_once_with([header], fix=True)

    def test_container_arguments_map_directories_into_the_project_mount(self):
        directories = [
            dev.REPO_ROOT / "components" / "hal",
            dev.REPO_ROOT / "mcgowan",
        ]
        self.assertEqual(
            dev._tidy_container_arguments(directories, fix=True),
            [
                "clang-tidy",
                "--fix",
                "/project/components/hal",
                "/project/mcgowan",
            ],
        )

    def test_container_arguments_map_files_into_the_project_mount(self):
        header = (
            dev.REPO_ROOT / "components" / "espidfcpp" / "libespidfcpp"
            / "include" / "espidfcpp" / "nvs.hpp"
        )
        container_path = (
            "/project/components/espidfcpp/libespidfcpp/include/"
            "espidfcpp/nvs.hpp"
        )
        self.assertEqual(
            dev._tidy_container_arguments([header], fix=True),
            ["clang-tidy", "--fix", container_path],
        )

    def test_resolved_directories_survive_the_container_hop(self):
        # The hop runs in /project, so the host paths must be container paths.
        directories = [
            dev.REPO_ROOT / "components" / "hal",
            dev.REPO_ROOT / "mcgowan",
        ]
        arguments = dev._tidy_container_arguments(directories)
        self.assertEqual(dev._parse_tidy_scopes(arguments[1:]), directories)

    def test_main_forwards_fix_to_the_command(self):
        prog = str(dev.REPO_ROOT / "scripts" / "dev.py")
        components = dev.REPO_ROOT / "components"
        with mock.patch.object(dev, "cmd_clang_tidy", return_value=0) as tidy:
            rc = dev.main([prog, "clang-tidy", str(components), "--fix"])
        self.assertEqual(rc, 0)
        tidy.assert_called_once_with([components], fix=True)


class TidyDirectoryTests(unittest.TestCase):
    """`clang-tidy` arguments are repository directories or files."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        (self.root / "components" / "hal").mkdir(parents=True)

    def test_a_relative_directory_is_resolved_against_the_caller(self):
        self.assertEqual(
            dev._parse_directories(
                ["components/hal"], root=self.root, cwd=self.root
            ),
            [self.root / "components" / "hal"],
        )

    def test_a_container_path_works_from_the_host(self):
        # `/project` is the container's name for the repository root.
        self.assertEqual(
            dev._parse_directories(["/project/components"], root=self.root),
            [self.root / "components"],
        )

    def test_a_file_is_not_a_directory(self):
        source = self.root / "components" / "hal" / "x.cpp"
        source.write_text("")
        self.assertIsNone(
            dev._parse_directories([str(source)], root=self.root)
        )

    def test_a_source_file_is_a_valid_tidy_scope(self):
        source = self.root / "components" / "hal" / "x.cpp"
        source.write_text("")
        self.assertEqual(
            dev._parse_path_scopes(
                [str(source)],
                extensions=dev.TIDY_FILE_EXTENSIONS,
                root=self.root,
            ),
            [source],
        )

    def test_a_header_is_a_valid_tidy_scope(self):
        header = self.root / "components" / "hal" / "x.hpp"
        header.write_text("")
        self.assertEqual(
            dev._parse_path_scopes(
                [str(header)],
                extensions=dev.TIDY_FILE_EXTENSIONS,
                root=self.root,
            ),
            [header],
        )

    def test_a_quoted_glob_expands_to_tidy_scopes(self):
        directory = self.root / "components" / "hal"
        source = directory / "x.cpp"
        header = directory / "x.hpp"
        note = directory / "x.txt"
        for path in (source, header, note):
            path.write_text("")
        pattern = str(directory / "x.*")
        self.assertEqual(
            dev._parse_path_scopes(
                [pattern],
                extensions=dev.TIDY_FILE_EXTENSIONS,
                root=self.root,
            ),
            [source, header],
        )

    def test_a_missing_directory_is_rejected(self):
        self.assertIsNone(
            dev._parse_directories(
                ["components/nope"], root=self.root, cwd=self.root
            )
        )

    def test_a_directory_outside_the_repository_is_rejected(self):
        self.assertIsNone(
            dev._parse_directories([str(self.root.parent)], root=self.root)
        )

    def test_no_arguments_means_every_discovered_project_in_layer_order(self):
        self.assertEqual(
            dev._parse_tidy_scopes([]),
            [
                project.directory
                for project in dev._espidf_projects_under(dev.REPO_ROOT)
            ],
        )

    def test_an_unknown_argument_is_reported_and_rejected(self):
        stderr = io.StringIO()
        with redirect_stderr(stderr):
            self.assertIsNone(dev._parse_tidy_scopes(["no-such-scope"]))
        self.assertIn("no-such-scope", stderr.getvalue())


class TidyDatabaseDiscoveryTests(unittest.TestCase):
    """`_discover_tidy_databases` reads only the trees `build` writes."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        for relative, name, target in (
            ("mcgowan", "mcgowan", "esp32s3"),
            ("components/a", "a", "linux"),
            ("components/b", "b", "esp32s3"),
            ("components/c", "c", "linux"),
        ):
            directory = self.root / relative
            directory.mkdir(parents=True)
            (directory / "CMakeLists.txt").write_text(
                "include($ENV{IDF_PATH}/tools/cmake/project.cmake)\n"
                f"project({name})\n"
            )
            (directory / "sdkconfig.defaults").write_text(
                f'CONFIG_IDF_TARGET="{target}"\n'
            )
        for relative in (
            "components/a/build_linux",
            "mcgowan/build_esp32s3",
            "components/b/build_esp32s3",
            "components/c/build_linux",
            "components/a/cmake-build-debug",
            "components/a/build_linux/nested/build_linux",
            ".git/scratch/build_linux",
            "third_party/sml/build_linux",
            "mcgowan/build_esp32s3_analyzer",
            "components/a/build_linux_analyzer",
            "components/b/build_esp32s3_analyzer",
        ):
            directory = self.root / relative
            directory.mkdir(parents=True, exist_ok=True)
            (directory / "compile_commands.json").write_text("[]")

    def test_only_build_linux_and_build_esp32s3_are_considered(self):
        # The analyzed subprojects' databases come first (firmware first), so
        # shared sources keep the flags of the chip build; the projects found
        # only by a directory scope put build_linux first, because the host
        # build is the variant CI runs.
        self.assertEqual(
            dev._discover_tidy_databases(self.root),
            [
                self.root / "mcgowan/build_esp32s3" / "compile_commands.json",
                self.root / "components/a/build_linux"
                / "compile_commands.json",
                self.root / "components/c/build_linux"
                / "compile_commands.json",
                self.root / "components/b/build_esp32s3"
                / "compile_commands.json",
            ],
        )

    def test_analyzer_trees_are_not_tidy_database_sources(self):
        self.assertEqual(
            set(dev.TIDY_BUILD_DIRS),
            {dev.FW_BUILD_DIR, dev.TEST_BUILD_DIR},
        )
        self.assertFalse(
            set(dev.TIDY_BUILD_DIRS) & set(dev.ANALYZER_BUILD_DIRS)
        )
        self.assertTrue(
            set(dev.ANALYZER_BUILD_DIRS).issubset(dev.DISCOVERY_PRUNE_DIRS)
        )


class TidyUnitsUnderTests(unittest.TestCase):
    """A directory scope takes only the units below it that still exist."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.hal = self.root / "components" / "hal"
        self.logic = self.root / "components" / "logic"
        self.hal.mkdir(parents=True)
        self.logic.mkdir(parents=True)
        self.hal_source = self.hal / "a.cpp"
        self.hal_source.write_text("")
        self.logic_source = self.logic / "b.cpp"
        self.logic_source.write_text("")
        self.missing = self.hal / "gone.cpp"
        self.vendored = self.root / "third_party" / "sml" / "c.cpp"
        self.vendored.parent.mkdir(parents=True)
        self.vendored.write_text("")
        self.database = self.root / "build_linux" / "compile_commands.json"
        self.database.parent.mkdir()
        self.database.write_text(json.dumps([
            {"file": str(self.hal_source)},
            {"file": str(self.hal / "header.hpp")},
            {"file": str(self.logic_source)},
            {"file": str(self.missing)},
            {"file": str(self.vendored)},
        ]))

    def test_units_are_limited_to_the_directory(self):
        units = dev._tidy_units_under(
            self.hal, [self.database], root=self.root
        )
        self.assertEqual(units, [{"file": str(self.hal_source)}])

    def test_a_missing_source_is_skipped(self):
        # A stale build tree lists sources that have moved away.
        units = dev._tidy_units_under(
            self.hal, [self.database], root=self.root
        )
        self.assertNotIn({"file": str(self.missing)}, units)


class TidyFileScopeTests(unittest.TestCase):
    """Explicit files get a compile entry, including headers."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.component = self.root / "components" / "espidfcpp"
        self.component.mkdir(parents=True)
        self.source = self.component / "nvs.cpp"
        self.header = self.component / "nvs.hpp"
        self.other = self.component / "other.cpp"
        for path in (self.source, self.header, self.other):
            path.write_text("")
        self.database = self.root / "build_linux" / "compile_commands.json"
        self.database.parent.mkdir()
        self.entries = [
            {
                "directory": str(self.root),
                "file": str(self.other),
                "command": f"g++ -c {self.other}",
            },
            {
                "directory": str(self.root),
                "file": str(self.source),
                "command": f"g++ -c {self.source}",
            },
        ]
        self.database.write_text(json.dumps(self.entries))

    def test_an_explicit_translation_unit_uses_its_own_entry(self):
        self.assertEqual(
            dev._tidy_entry_for_file(
                self.source, [self.database], root=self.root
            ),
            self.entries[1],
        )

    def test_a_header_borrows_the_matching_translation_unit_flags(self):
        entry = dev._tidy_entry_for_file(
            self.header, [self.database], root=self.root
        )
        self.assertEqual(entry["file"], str(self.header))
        self.assertIn(str(self.header), entry["command"])
        self.assertNotIn(str(self.source), entry["command"])

    def test_argument_lists_are_retargeted_too(self):
        database = self.root / "build_args" / "compile_commands.json"
        database.parent.mkdir()
        database.write_text(json.dumps([
            {
                "directory": str(self.root),
                "file": str(self.source),
                "arguments": ["g++", "-c", str(self.source)],
            }
        ]))
        entry = dev._tidy_entry_for_file(
            self.header, [database], root=self.root
        )
        self.assertEqual(entry["arguments"][-1], str(self.header))

    def test_a_source_without_a_database_entry_is_reported(self):
        missing = self.component / "missing.cpp"
        missing.write_text("")
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(
                dev._tidy_entry_for_file(
                    missing, [self.database], root=self.root
                )
            )
        self.assertIn("no compile database entry", err.getvalue())

    def test_a_header_without_any_candidates_is_reported(self):
        empty = self.root / "empty" / "compile_commands.json"
        empty.parent.mkdir()
        empty.write_text("[]")
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(
                dev._tidy_entry_for_file(
                    self.header, [empty], root=self.root
                )
            )
        self.assertIn("no C++ compile database entry", err.getvalue())

    def test_directory_scopes_still_exclude_headers(self):
        units = dev._unique_tidy_units(
            [{"file": str(self.header)}], root=self.root
        )
        self.assertEqual(units, [])

    def test_explicit_file_scopes_keep_headers(self):
        units = dev._unique_tidy_units(
            [{"file": str(self.header)}], root=self.root, allow_headers=True
        )
        self.assertEqual(len(units), 1)


class TidyGateTests(unittest.TestCase):
    """`clang-tidy` is wired into CI."""

    def test_ci_runs_tidy_after_the_build(self):
        # clang-tidy consumes the compile databases, so it must come after the
        # step that produces them.
        workflow = (
            dev.REPO_ROOT / ".github" / "workflows" / "ci.yml"
        ).read_text()
        build = workflow.index("python3 ./scripts/dev.py build")
        tidy = workflow.index("python3 ./scripts/dev.py clang-tidy")
        self.assertLess(build, tidy)

    def test_ci_needs_no_clean_between_the_gates(self):
        # The analyzer owns separate build_*_analyzer trees, so it neither
        # disturbs the sanitizer build nor depends on it (issue #193).
        workflow = (
            dev.REPO_ROOT / ".github" / "workflows" / "ci.yml"
        ).read_text()
        self.assertIn("python3 ./scripts/dev.py build --analyzer", workflow)
        self.assertNotIn("python3 ./scripts/dev.py clean", workflow)


class StagedFormatCheckTests(unittest.TestCase):
    """`format-check-staged` must reproduce the style `format` would apply.

    clang-format discovers style by searching *upward* from each source file,
    so a nested `.clang-format` overrides the root one. `format` runs on the
    real working tree and honors that; `format-check-staged` runs on a
    materialized temp tree, so it has to recreate the same layout or the two
    disagree.

    They did disagree: only the root `.clang-format` was copied into the temp
    tree, so a nested `DisableFormat: true` (over vendored code) was ignored
    and the staged check rejected files that `format` leaves untouched. These
    tests pin the ancestor-search behavior that fixes it.
    """

    def _git(self, repo, *args):
        """Run git in `repo` (a scratch repository) and return stdout."""
        return subprocess.run(
            ("git", *args),
            cwd=repo,
            capture_output=True,
            text=True,
            check=True,
        ).stdout

    def _scratch_repo(self):
        """A throwaway git repository, so no test touches the real index."""
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        repo = Path(tmp.name)
        self._git(repo, "init", "-q", ".")
        self._git(repo, "config", "user.email", "test@example.com")
        self._git(repo, "config", "user.name", "test")
        return repo

    def _write(self, repo, relative, content):
        """Write `content` to `repo/relative`, creating parent directories."""
        path = repo / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)
        return path

    def _stage(self, repo, *relative):
        """Stage the named paths (paths are relative to `repo`)."""
        self._git(repo, "add", "--", *relative)

    def _commit(self, repo, message="snapshot"):
        """Commit the current index so later changes read as staged."""
        self._git(repo, "commit", "-q", "-m", message)

    # -- style discovery ----------------------------------------------------

    def test_style_files_are_found_by_ancestor_search(self):
        # Both the root style and the nested one apply to a nested source.
        repo = self._scratch_repo()
        self._write(repo, ".clang-format", "Root\n")
        self._write(repo, "vendor/.clang-format", "DisableFormat: true\n")
        self._write(repo, "vendor/lib/x.cpp", "int x;\n")
        self.assertEqual(
            dev._style_files_for(["vendor/lib/x.cpp"], repo),
            [".clang-format", "vendor/.clang-format"],
        )

    def test_style_discovery_only_walks_ancestors_of_the_given_files(self):
        # A style file in an unrelated tree cannot affect these files, so it
        # must not be materialized (it would just be dead weight).
        repo = self._scratch_repo()
        self._write(repo, ".clang-format", "Root\n")
        self._write(repo, "other/.clang-format", "Unrelated\n")
        self._write(repo, "mcgowan/main/x.cpp", "int x;\n")
        self.assertEqual(
            dev._style_files_for(["mcgowan/main/x.cpp"], repo),
            [".clang-format"],
        )

    def test_style_discovery_includes_the_clang_format_ignore_file(self):
        repo = self._scratch_repo()
        self._write(repo, ".clang-format", "Root\n")
        self._write(repo, "vendor/.clang-format-ignore", "*.c\n")
        self._write(repo, "vendor/x.cpp", "int x;\n")
        self.assertEqual(
            dev._style_files_for(["vendor/x.cpp"], repo),
            [".clang-format", "vendor/.clang-format-ignore"],
        )

    def test_style_discovery_finds_the_real_root_style(self):
        # Against the actual repository, a real source file resolves to the
        # committed root style (which must stay tracked for a fresh clone).
        self.assertEqual(
            dev._style_files_for(
                ["components/logic/liblogic/include/logic/led_task.hpp"]
            ),
            [".clang-format"],
        )

    # -- materialization ----------------------------------------------------

    def test_materialize_copies_a_nested_style_to_its_relative_path(self):
        # The nested style must land at the same depth in the temp tree, or
        # clang-format's upward search will not reach it.
        repo = self._scratch_repo()
        self._write(repo, ".clang-format", "Root\n")
        self._write(repo, "vendor/.clang-format", "DisableFormat: true\n")
        self._write(repo, "vendor/x.cpp", "int   x;\n")
        self._stage(repo, ".clang-format", "vendor/.clang-format")
        self._stage(repo, "vendor/x.cpp")

        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            dev._materialize_staged(["vendor/x.cpp"], tmp_dir, repo)
            self.assertEqual(
                (tmp_dir / ".clang-format").read_text(), "Root\n"
            )
            self.assertEqual(
                (tmp_dir / "vendor" / ".clang-format").read_text(),
                "DisableFormat: true\n",
            )
            self.assertEqual(
                (tmp_dir / "vendor" / "x.cpp").read_text(), "int   x;\n"
            )

    def test_materialize_uses_the_staged_content_not_the_working_copy(self):
        # The check must validate what is about to be committed, so an
        # unstaged edit in the working tree is irrelevant.
        repo = self._scratch_repo()
        self._write(repo, ".clang-format", "Root\n")
        self._write(repo, "x.cpp", "int staged;\n")
        self._stage(repo, ".clang-format", "x.cpp")
        self._write(repo, "x.cpp", "int working_tree;\n")

        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            dev._materialize_staged(["x.cpp"], tmp_dir, repo)
            self.assertEqual(
                (tmp_dir / "x.cpp").read_text(), "int staged;\n"
            )

    def test_materialize_skips_a_style_file_staged_for_deletion(self):
        # A style file being removed is not part of the commit, so the temp
        # tree must not contain it (otherwise the check would use a style the
        # commit no longer has). `git rm --cached` keeps the working copy,
        # which is exactly the case the ancestor search still finds.
        repo = self._scratch_repo()
        self._write(repo, ".clang-format", "Root\n")
        self._write(repo, "vendor/.clang-format", "DisableFormat: true\n")
        self._write(repo, "x.cpp", "int   x;\n")
        self._stage(repo, ".clang-format", "vendor/.clang-format", "x.cpp")
        self._commit(repo)
        self._git(repo, "rm", "-q", "--cached", "--", "vendor/.clang-format")
        self._write(repo, "x.cpp", "int   changed;\n")
        self._stage(repo, "x.cpp")

        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            dev._materialize_staged(["x.cpp"], tmp_dir, repo)
            self.assertTrue((tmp_dir / ".clang-format").is_file())
            self.assertFalse((tmp_dir / "vendor" / ".clang-format").exists())

    def test_materialize_includes_an_untracked_style_file(self):
        # `format` honors a style file in the working tree whether or not it is
        # tracked; the staged check must agree rather than silently fall back
        # to the root style.
        repo = self._scratch_repo()
        self._write(repo, ".clang-format", "Root\n")
        self._write(repo, "vendor/.clang-format", "DisableFormat: true\n")
        self._write(repo, "vendor/x.cpp", "int   x;\n")
        self._stage(repo, ".clang-format", "vendor/x.cpp")

        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            dev._materialize_staged(["vendor/x.cpp"], tmp_dir, repo)
            self.assertEqual(
                (tmp_dir / "vendor" / ".clang-format").read_text(),
                "DisableFormat: true\n",
            )

    # -- end to end, with a real clang-format ------------------------------

    def _format_check_in_tree(self, repo, files):
        """Materialize `files` from `repo` and run the real staged check."""
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            dev._materialize_staged(files, tmp_dir, repo)
            return dev._run_staged_format_check(tmp_dir, files)

    @unittest.skipUnless(
        shutil.which("clang-format"), "clang-format is not on PATH"
    )
    def test_nested_disable_format_style_lets_unformatted_code_pass(self):
        # The regression: the nested `DisableFormat: true` used to be dropped,
        # so this unformatted (but deliberately unformatted) file was rejected.
        repo = self._scratch_repo()
        self._write(repo, ".clang-format", "BasedOnStyle: Google\n")
        self._write(repo, "vendor/.clang-format", "DisableFormat: true\n")
        self._write(repo, "vendor/x.cpp", "int   x(int   y){return y;}\n")
        self._stage(repo, ".clang-format", "vendor/.clang-format")
        self._stage(repo, "vendor/x.cpp")
        self.assertEqual(self._format_check_in_tree(repo, ["vendor/x.cpp"]), 0)

    @unittest.skipUnless(
        shutil.which("clang-format"), "clang-format is not on PATH"
    )
    def test_root_style_still_rejects_unformatted_code(self):
        # The fix must not blunt the check: with no nested exemption, the very
        # same code is still rejected.
        repo = self._scratch_repo()
        self._write(repo, ".clang-format", "BasedOnStyle: Google\n")
        self._write(repo, "vendor/x.cpp", "int   x(int   y){return y;}\n")
        self._stage(repo, ".clang-format", "vendor/x.cpp")
        self.assertNotEqual(
            self._format_check_in_tree(repo, ["vendor/x.cpp"]), 0
        )

    # -- directory filtering ------------------------------------------------

    def test_staged_files_can_be_scoped_to_a_directory(self):
        repo = self._scratch_repo()
        self._write(repo, "components/a/x.cpp", "int x;\n")
        self._write(repo, "components/b/y.cpp", "int y;\n")
        self._write(repo, "components/a/readme.md", "docs\n")
        self._stage(repo, "components/a", "components/b")
        self.assertEqual(
            dev._staged_files([repo / "components" / "a"], root=repo),
            ["components/a/x.cpp"],
        )

    def test_staged_files_drop_vendored_and_deleted_files(self):
        repo = self._scratch_repo()
        self._write(repo, "third_party/x.cpp", "int x;\n")
        self._write(repo, "components/keep.cpp", "int y;\n")
        self._write(repo, "components/gone.cpp", "int z;\n")
        self._stage(repo, ".")
        self._commit(repo)

        self._write(repo, "third_party/x.cpp", "int x = 1;\n")
        self._write(repo, "components/keep.cpp", "int y = 1;\n")
        (repo / "components/gone.cpp").unlink()
        self._git(repo, "add", "-A")
        self.assertEqual(
            dev._staged_files([repo], root=repo),
            ["components/keep.cpp"],
        )


class FormatCommandTests(unittest.TestCase):
    """`format` and its checks operate on the directories they are given."""

    def setUp(self):
        self.calls = []
        self.hops = []
        self._original_run = dev.run
        self._original_change_to_container = dev.change_to_container

        def fake_run(cmd, cwd=dev.REPO_ROOT):
            self.calls.append(list(cmd))
            return 0

        def fake_change_to_container(trailing=None):
            self.hops.append(trailing)

        dev.run = fake_run
        dev.change_to_container = fake_change_to_container

    def tearDown(self):
        dev.run = self._original_run
        dev.change_to_container = self._original_change_to_container

    def test_format_scopes_to_the_directory(self):
        utility = dev.REPO_ROOT / "components" / "utility"
        with mock.patch.object(
            dev,
            "source_files",
            return_value=["components/utility/x.cpp"],
        ) as files:
            self.assertEqual(dev.cmd_format([str(utility)]), 0)
        files.assert_any_call([utility])
        self.assertEqual(
            self.calls,
            [["clang-format", "-i", "components/utility/x.cpp"]],
        )
        self.assertEqual(
            self.hops, [["format", "/project/components/utility"]]
        )

    def test_format_check_scopes_to_the_directory(self):
        components = dev.REPO_ROOT / "components"
        with mock.patch.object(
            dev, "source_files", return_value=["components/x.cpp"]
        ) as files:
            self.assertEqual(dev.cmd_format_check([str(components)]), 0)
        files.assert_any_call([components])
        self.assertEqual(
            self.calls,
            [["clang-format", "--dry-run", "--Werror", "components/x.cpp"]],
        )
        self.assertEqual(
            self.hops, [["format-check", "/project/components"]]
        )

    def test_format_check_starts_from_the_caller_directory(self):
        utility = dev.REPO_ROOT / "components" / "utility"
        with (
            mock.patch.object(
                dev, "_start_directory", return_value=utility
            ),
            mock.patch.object(
                dev,
                "source_files",
                return_value=["components/utility/x.cpp"],
            ) as files,
        ):
            self.assertEqual(dev.cmd_format_check([]), 0)
        files.assert_any_call([utility])
        self.assertEqual(
            self.hops,
            [["format-check", "/project/components/utility"]],
        )

    def test_format_climbs_from_a_directory_without_sources(self):
        # `docker/` holds no C/C++ source, so `format` cannot run there and
        # climbs to the nearest parent that has some (the repository root).
        empty = dev.REPO_ROOT / "docker"

        def fake_sources(directories):
            return {
                (empty,): [],
                (dev.REPO_ROOT,): ["mcgowan/src/x.cpp"],
            }[tuple(directories)]

        with mock.patch.object(dev, "source_files", fake_sources):
            self.assertEqual(dev.cmd_format([str(empty)]), 0)
        self.assertEqual(
            self.calls,
            [["clang-format", "-i", "mcgowan/src/x.cpp"]],
        )

    def test_format_check_staged_scopes_to_the_directory(self):
        utility = dev.REPO_ROOT / "components" / "utility"
        with mock.patch.object(
            dev, "_staged_files", return_value=[]
        ) as staged:
            self.assertEqual(
                dev.cmd_format_check_staged([str(utility)]), 0
            )
        staged.assert_called_once_with([utility])
        self.assertEqual(
            self.hops,
            [["format-check-staged", "/project/components/utility"]],
        )

    def test_format_accepts_a_file_argument(self):
        relative = (
            "components/espidfcpp/libespidfcpp/include/espidfcpp/nvs.hpp"
        )
        source = dev.REPO_ROOT / relative
        with mock.patch.object(
            dev, "source_files", return_value=[relative]
        ) as files:
            self.assertEqual(dev.cmd_format([str(source)]), 0)
        files.assert_called_once_with([source])
        self.assertEqual(self.calls, [["clang-format", "-i", relative]])
        self.assertEqual(self.hops, [["format", f"/project/{relative}"]])

    def test_format_scopes_are_reordered_by_layer(self):
        utility = dev.REPO_ROOT / "components" / "utility"
        firmware = dev.REPO_ROOT / "mcgowan" / "src" / "main.cpp"
        self.assertEqual(
            dev._format_scopes([str(firmware), str(utility)]),
            [utility, firmware],
        )

    def test_format_check_accepts_mixed_directories_and_files(self):
        components = dev.REPO_ROOT / "components"
        relative = (
            "components/espidfcpp/libespidfcpp/include/espidfcpp/nvs.hpp"
        )
        source = dev.REPO_ROOT / relative
        with mock.patch.object(
            dev, "source_files", return_value=[relative]
        ) as files:
            self.assertEqual(
                dev.cmd_format_check([str(components), str(source)]), 0
            )
        files.assert_any_call([components, source])
        self.assertEqual(
            self.hops,
            [["format-check", "/project/components", f"/project/{relative}"]],
        )

    def test_format_parser_accepts_files_and_globs(self):
        args = dev._build_parser().parse_args([
            "format-check", "*/nvs.*", "components"
        ])
        self.assertEqual(args.directories, ["*/nvs.*", "components"])

    def test_main_forwards_directories_to_the_command(self):
        prog = str(dev.REPO_ROOT / "scripts" / "dev.py")
        components = str(dev.REPO_ROOT / "components")
        with mock.patch.object(
            dev, "cmd_format_check", return_value=0
        ) as command:
            self.assertEqual(
                dev.main([prog, "format-check", components]), 0
            )
        command.assert_called_once_with([components])


class PathScopeTests(unittest.TestCase):
    """`clang-tidy` and `format` accept directories, files, and globs."""

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.component = self.root / "components" / "hal"
        self.component.mkdir(parents=True)
        self.source = self.component / "x.cpp"
        self.header = self.component / "x.hpp"
        self.note = self.component / "x.txt"
        for path in (self.source, self.header, self.note):
            path.write_text("")

    def test_literal_directories_and_files_are_expanded_in_order(self):
        self.assertEqual(
            dev._expand_path_scopes(
                ["components/hal/x.cpp", "components/hal"],
                root=self.root,
                cwd=self.root,
            ),
            [self.source, self.component],
        )

    def test_a_quoted_glob_is_expanded_by_dev_py(self):
        self.assertEqual(
            dev._expand_path_scopes(
                ["components/hal/x.*"], root=self.root, cwd=self.root
            ),
            [self.source, self.header, self.note],
        )

    def test_a_container_path_is_mapped_before_expansion(self):
        self.assertEqual(
            dev._expand_path_scopes(
                ["/project/components/hal/x.hpp"], root=self.root
            ),
            [self.header],
        )

    def test_a_glob_with_no_matches_is_rejected(self):
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(
                dev._expand_path_scopes(
                    ["components/hal/*.xyz"], root=self.root, cwd=self.root
                )
            )
        self.assertIn("matches no files", err.getvalue())

    def test_a_path_outside_the_repository_is_rejected(self):
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(
                dev._expand_path_scopes(
                    [str(self.root.parent)], root=self.root
                )
            )
        self.assertIn("outside", err.getvalue())

    def test_a_non_source_file_is_rejected_explicitly(self):
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(
                dev._parse_path_scopes(
                    ["components/hal/x.txt"], root=self.root, cwd=self.root
                )
            )
        self.assertIn("not a source file", err.getvalue())

    def test_a_glob_ignores_its_non_source_matches(self):
        self.assertEqual(
            dev._parse_path_scopes(
                ["components/hal/x.*"], root=self.root, cwd=self.root
            ),
            [self.source, self.header],
        )

    def test_a_vendored_file_is_rejected_explicitly(self):
        vendored = self.root / "third_party" / "sml" / "x.hpp"
        vendored.parent.mkdir(parents=True)
        vendored.write_text("")
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(
                dev._parse_path_scopes(
                    [str(vendored)], root=self.root, cwd=self.root
                )
            )
        self.assertIn("vendored", err.getvalue())

    def test_a_vendored_directory_is_rejected_explicitly(self):
        vendored = self.root / "third_party" / "sml"
        vendored.mkdir(parents=True)
        err = io.StringIO()
        with redirect_stderr(err):
            self.assertIsNone(
                dev._parse_path_scopes(
                    [str(vendored)], root=self.root, cwd=self.root
                )
            )
        self.assertIn("vendored", err.getvalue())

    def test_a_glob_ignores_vendored_matches(self):
        vendored = self.root / "third_party" / "sml" / "x.hpp"
        vendored.parent.mkdir(parents=True)
        vendored.write_text("")
        self.assertEqual(
            dev._parse_path_scopes(
                ["third_party/sml/*"], root=self.root, cwd=self.root
            ),
            [],
        )

    def test_escalation_keeps_files_and_climbs_directories(self):
        empty = self.root / "docker"
        empty.mkdir()

        def projects_at(directory, root):
            return [directory] if directory == root else []

        with redirect_stderr(io.StringIO()):
            scopes = dev._escalated_scopes(
                [self.source, empty], projects_at, "sources", root=self.root
            )
        self.assertEqual(scopes, [self.source, self.root])


class SourceFileDiscoveryTests(unittest.TestCase):
    """`source_files` must see untracked sources, not just the index.

    `format` used to enumerate with plain `git ls-files`, whose default is the
    index. A brand-new source that had not been `git add`ed was therefore
    silently skipped: `format` left it untouched, and the pre-commit hook's
    `format-check-staged` (which reads the staged content by definition) then
    rejected the commit with a wall of violations. The fix enumerates
    `--cached --others --exclude-standard`, so `format` covers the working tree
    while still ignoring build output.
    """

    def _git(self, repo, *args):
        """Run git in `repo` (a scratch repository) and return stdout."""
        return subprocess.run(
            ("git", *args),
            cwd=repo,
            capture_output=True,
            text=True,
            check=True,
        ).stdout

    def _scratch_repo(self):
        """A throwaway git repository, so no test touches the real index."""
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        repo = Path(tmp.name)
        self._git(repo, "init", "-q", ".")
        self._git(repo, "config", "user.email", "test@example.com")
        self._git(repo, "config", "user.name", "test")
        return repo

    def _write(self, repo, relative, content):
        """Write `content` to `repo/relative`, creating parent directories."""
        path = repo / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)
        return path

    def _listed(self, repo):
        """The paths `_source_file_command` reports for a scratch repo."""
        # `_source_file_command` starts with "git"; `_git` adds that itself.
        argv = dev._source_file_command(roots=(".",))[1:]
        return self._git(repo, *argv).splitlines()

    # -- the command itself -------------------------------------------------

    def test_command_lists_cached_and_untracked_with_standard_excludes(self):
        # The three flags that matter: tracked files, untracked files, and the
        # `.gitignore` filter that keeps build output out.
        argv = dev._source_file_command()
        self.assertEqual(argv[:2], ["git", "ls-files"])
        self.assertIn("--cached", argv)
        self.assertIn("--others", argv)
        self.assertIn("--exclude-standard", argv)

    def test_command_is_scoped_to_roots(self):
        # The pathspec keeps `third_party/` (vendored, must stay
        # byte-identical) out of the walk.
        argv = dev._source_file_command()
        separator = argv.index("--")
        self.assertEqual(tuple(argv[separator + 1:]), dev.ROOTS)

    # -- selection ----------------------------------------------------------

    def test_selection_keeps_only_cpp_extensions(self):
        repo = self._scratch_repo()
        for name in ("a.cpp", "b.hpp", "c.h", "d.py", "e.txt"):
            self._write(repo, name, "")
        self.assertEqual(
            dev._select_sources(
                ["a.cpp", "b.hpp", "c.h", "d.py", "e.txt"], repo
            ),
            ["a.cpp", "b.hpp", "c.h"],
        )

    def test_selection_drops_vendored_paths(self):
        # Pointing at the repository root must not format `third_party/`.
        repo = self._scratch_repo()
        self._write(repo, "third_party/json/json.hpp", "")
        self._write(repo, "components/x.cpp", "")
        self.assertEqual(
            dev._select_sources(
                ["third_party/json/json.hpp", "components/x.cpp"], repo
            ),
            ["components/x.cpp"],
        )

    def test_source_files_can_be_scoped_to_a_directory(self):
        # The `format` commands pass their directory arguments here, so a
        # subdirectory must not list sources outside it.
        utility = dev.REPO_ROOT / "components" / "utility"
        files = dev.source_files([utility])
        self.assertTrue(files, "expected sources under components/utility")
        for path in files:
            self.assertTrue(
                path.startswith("components/utility/"), path
            )
            self.assertFalse(dev._is_vendored_path(path), path)

    def test_source_files_can_be_scoped_to_a_file(self):
        # A file scope is a git pathspec too, so `format x.hpp` selects only x.
        relative = (
            "components/espidfcpp/libespidfcpp/include/espidfcpp/nvs.hpp"
        )
        self.assertEqual(
            dev.source_files([dev.REPO_ROOT / relative]), [relative]
        )

    def test_selection_drops_paths_that_are_not_files(self):
        # A tracked-but-deleted file is still in the index; handing it to
        # clang-format would fail the run.
        repo = self._scratch_repo()
        self._write(repo, "kept.cpp", "")
        self.assertEqual(
            dev._select_sources(["kept.cpp", "gone.cpp"], repo), ["kept.cpp"]
        )

    def test_selection_is_sorted_and_deduplicated(self):
        repo = self._scratch_repo()
        self._write(repo, "b.cpp", "")
        self._write(repo, "a.cpp", "")
        self.assertEqual(
            dev._select_sources(["b.cpp", "a.cpp", "a.cpp"], repo),
            ["a.cpp", "b.cpp"],
        )

    # -- end to end, against a scratch repository ---------------------------

    def test_untracked_source_is_included(self):
        # The regression: a source that exists but is not in the index must
        # still be handed to clang-format.
        repo = self._scratch_repo()
        self._write(repo, "src/new.cpp", "int x;\n")
        self.assertTrue(
            any(path.endswith("src/new.cpp") for path in self._listed(repo)),
            self._listed(repo),
        )

    def test_ignored_source_is_excluded(self):
        # `--exclude-standard` must keep build trees out of the walk even
        # though they are untracked.
        repo = self._scratch_repo()
        self._write(repo, ".gitignore", "build/\n")
        self._write(repo, "build/generated.cpp", "int x;\n")
        self._write(repo, "src/real.cpp", "int x;\n")
        listed = self._listed(repo)
        self.assertTrue(
            any(p.endswith("src/real.cpp") for p in listed), listed
        )
        self.assertFalse(
            any("generated.cpp" in p for p in listed), listed
        )

    def test_tracked_and_untracked_sources_are_both_listed(self):
        # `--cached` alone lists only the first and `--others` only the
        # second, so both flags are required.
        repo = self._scratch_repo()
        self._write(repo, "src/tracked.cpp", "int x;\n")
        self._git(repo, "add", "--", "src/tracked.cpp")
        self._write(repo, "src/untracked.cpp", "int x;\n")
        listed = self._listed(repo)
        self.assertTrue(
            any(p.endswith("src/tracked.cpp") for p in listed), listed
        )
        self.assertTrue(
            any(p.endswith("src/untracked.cpp") for p in listed), listed
        )


class HalComponentCoverageTests(unittest.TestCase):
    """The HAL components must stay inside the quality checks.

    clang-format takes its file list from `dev.ROOTS`, and the clang-tidy
    header filter is derived from the same list. Move the HAL components
    into a directory `ROOTS` does not name and both gates silently stop
    covering them: nothing under the component is formatted, and no
    diagnostic is ever reported for one of its headers. Nothing fails, so
    the coverage has to be asserted.

    The components are therefore found by *name* rather than by a fixed
    path. They move around — they were under `components/`, and the
    `platform_layers` skill treats them as the hardware-abstraction layer —
    and a test pinned to the old path would either have to be rewritten on
    every move or, worse, keep passing while the move broke the gates.
    """

    HAL_COMPONENTS = ("hal_stub", "hal_hwsim")

    # Directories that never hold a component of ours: the vendored trees
    # (copied verbatim from upstream), the git metadata, and the IDE state.
    SKIP_DIRS = frozenset({
        ".git", ".idea", "third_party", "build_root", "__pycache__",
    })

    def _component_dirs(self):
        """Map each HAL component name to the directories implementing it.

        A directory is a component when its name is the component name and
        it holds a `CMakeLists.txt` that registers one. The walk prunes the
        vendored trees and the build directories, which are large and hold
        nothing of ours.
        """
        found = {}
        for root, dirnames, _ in os.walk(dev.REPO_ROOT):
            dirnames[:] = [
                name
                for name in dirnames
                if name not in self.SKIP_DIRS
                and not name.startswith("build_")
                and not name.startswith("cmake-build-")
            ]
            name = Path(root).name
            if name not in self.HAL_COMPONENTS:
                continue
            cmake = Path(root) / "CMakeLists.txt"
            if not cmake.is_file():
                continue
            if "idf_component_register" not in cmake.read_text():
                continue
            found.setdefault(name, []).append(Path(root))
        return found

    def _sources_of(self, component_dir):
        """The C/C++ sources of one component, relative to the repository."""
        return sorted(
            str(path.relative_to(dev.REPO_ROOT))
            for path in component_dir.rglob("*")
            if path.is_file() and path.suffix in dev.EXTENSIONS
        )

    def test_every_hal_component_is_found(self):
        # The finder itself must work, or the checks below would pass
        # vacuously — which is exactly the failure they exist to catch.
        found = self._component_dirs()
        for name in self.HAL_COMPONENTS:
            self.assertIn(name, found, name)
            self.assertEqual(len(found[name]), 1, name)

    def test_every_hal_component_is_under_a_formatted_root(self):
        # `ROOTS` is the pathspec `git ls-files` uses, so a component outside
        # every root is invisible to clang-format.
        roots = tuple(dev.REPO_ROOT / root for root in dev.ROOTS)
        for name, dirs in self._component_dirs().items():
            for path in dirs:
                self.assertTrue(
                    any(root in path.parents for root in roots),
                    f"{name} is not under any ROOTS entry: {path}",
                )

    def test_every_hal_source_is_formatted(self):
        # The file list `format` and `format-check` operate on must contain
        # every source of every HAL component.
        listed = set(dev.source_files())
        for name, dirs in self._component_dirs().items():
            for component_dir in dirs:
                for source in self._sources_of(component_dir):
                    self.assertIn(source, listed, source)

    def test_the_tidy_header_filter_matches_the_hal_headers(self):
        # A diagnostic is reported only when it lands in a file the filter
        # matches, so a HAL header outside the filter is a header whose
        # problems nobody ever sees.
        pattern = re.compile(dev._tidy_header_filter())
        for name, dirs in self._component_dirs().items():
            for component_dir in dirs:
                for source in self._sources_of(component_dir):
                    path = dev.REPO_ROOT / source
                    self.assertIsNotNone(
                        pattern.match(str(path)), f"{name}: {path}"
                    )


class PythonSourceDiscoveryTests(unittest.TestCase):
    """`python_sources` must find Python that is not named `*.py`.

    The one script that matters most is `.githooks/pre-commit`: Python by
    shebang, with no extension, and the gate that runs before every commit. A
    file-name-only walk would silently skip it, which is why selection also
    reads the first line. Vendored trees (`third_party/`) are ours to keep
    byte-identical, so they are dropped even though the walk is
    repository-wide.
    """

    def _git(self, repo, *args):
        """Run git in `repo` (a scratch repository) and return stdout."""
        return subprocess.run(
            ("git", *args),
            cwd=repo,
            capture_output=True,
            text=True,
            check=True,
        ).stdout

    def _scratch_repo(self):
        """A throwaway git repository, so no test touches the real index."""
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        repo = Path(tmp.name)
        self._git(repo, "init", "-q", ".")
        self._git(repo, "config", "user.email", "test@example.com")
        self._git(repo, "config", "user.name", "test")
        return repo

    def _write(self, repo, relative, content):
        """Write `content` to `repo/relative`, creating parent directories."""
        path = repo / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)
        return path

    # -- vendored trees -----------------------------------------------------

    def test_vendored_paths_are_recognised(self):
        # Only a top-level `third_party`; a directory merely *named* that
        # deeper in the tree is ours and must stay in scope.
        self.assertTrue(dev._is_vendored_path("third_party/json/json.hpp"))
        self.assertTrue(dev._is_vendored_path("third_party"))
        self.assertFalse(dev._is_vendored_path("components/third_party/x.py"))
        self.assertFalse(dev._is_vendored_path("scripts/dev.py"))
        self.assertFalse(dev._is_vendored_path("third_partyish/x.py"))

    # -- command ------------------------------------------------------------

    def test_command_uses_the_container_interpreter_module_form(self):
        # `python3 -m pycodestyle` (not the console script) so the checker is
        # the one belonging to the container's interpreter; defaults only, so
        # the result matches a bare `pycodestyle` run.
        self.assertEqual(
            dev._pycodestyle_command(["a.py", "b.py"]),
            ["python3", "-m", "pycodestyle", "a.py", "b.py"],
        )

    def test_command_passes_no_options_of_its_own(self):
        # An option here would make this gate and `pycodestyle` disagree; the
        # repository conforms to the tool's defaults (79 columns).
        self.assertEqual(dev.PYCODESTYLE_ARGS, ())

    # -- selection ----------------------------------------------------------

    def test_selection_keeps_dot_py_files(self):
        repo = self._scratch_repo()
        self._write(repo, "scripts/a.py", "")
        self._write(repo, "scripts/b.cpp", "")
        self.assertEqual(
            dev._select_python_sources(
                ["scripts/a.py", "scripts/b.cpp"], repo
            ),
            ["scripts/a.py"],
        )

    def test_selection_finds_a_python_shebang_without_an_extension(self):
        # The regression class: `.githooks/pre-commit` is Python with no
        # suffix, so a name-only filter drops the most important script.
        repo = self._scratch_repo()
        self._write(repo, ".githooks/pre-commit", "#!/usr/bin/env python3\n")
        self.assertEqual(
            dev._select_python_sources([".githooks/pre-commit"], repo),
            [".githooks/pre-commit"],
        )

    def test_selection_accepts_the_other_python_shebang_forms(self):
        repo = self._scratch_repo()
        for name, first_line in (
            ("bin/a", "#!/usr/bin/python\n"),
            ("bin/b", "#!/usr/bin/env python3.12\n"),
            ("bin/c", "#!/opt/esp/python_env/bin/python3\n"),
        ):
            with self.subTest(name=name):
                self._write(repo, name, first_line)
                self.assertEqual(
                    dev._select_python_sources([name], repo), [name]
                )

    def test_selection_rejects_a_non_python_shebang(self):
        # A bash script is not a Python file just because it has a shebang.
        repo = self._scratch_repo()
        self._write(repo, "bin/run.sh", "#!/bin/bash\necho hi\n")
        self.assertEqual(dev._select_python_sources(["bin/run.sh"], repo), [])

    def test_selection_rejects_a_python_mention_that_is_not_a_shebang(self):
        # Only the FIRST line counts, and it must start with `#!`.
        repo = self._scratch_repo()
        self._write(repo, "notes.txt", "run this with python3\n")
        self.assertEqual(dev._select_python_sources(["notes.txt"], repo), [])

    def test_selection_drops_vendored_trees(self):
        repo = self._scratch_repo()
        self._write(repo, "third_party/json/setup.py", "")
        self._write(repo, "scripts/ours.py", "")
        self.assertEqual(
            dev._select_python_sources(
                ["third_party/json/setup.py", "scripts/ours.py"], repo
            ),
            ["scripts/ours.py"],
        )

    def test_selection_drops_paths_that_are_not_files(self):
        # git still lists a tracked file that has been deleted; pycodestyle
        # would fail on it.
        repo = self._scratch_repo()
        self._write(repo, "kept.py", "")
        self.assertEqual(
            dev._select_python_sources(["kept.py", "gone.py"], repo),
            ["kept.py"],
        )

    def test_selection_is_sorted_and_deduplicated(self):
        repo = self._scratch_repo()
        for name in ("b.py", "a.py"):
            self._write(repo, name, "")
        self.assertEqual(
            dev._select_python_sources(["b.py", "a.py", "a.py"], repo),
            ["a.py", "b.py"],
        )

    def test_selection_survives_a_non_utf8_shebang(self):
        # The first line is read as bytes, so a file that is not valid UTF-8
        # does not raise on a candidate that is not Python at all.
        repo = self._scratch_repo()
        self._write(repo, "bin/blob", "")
        (repo / "bin" / "blob").write_bytes(b"#!\xff\xfe binary\n")
        self.assertEqual(dev._select_python_sources(["bin/blob"], repo), [])

    # -- end to end, against a scratch repository ---------------------------

    def _listed(self, repo):
        """The paths `python_sources`' enumeration reports for a repo."""
        argv = dev._source_file_command(roots=(".",))[1:]
        listed = self._git(repo, *argv).splitlines()
        return dev._select_python_sources(listed, repo)

    def test_untracked_python_is_included(self):
        # The same `--cached --others --exclude-standard` semantics as
        # `format`, so a new file needs no `git add` first.
        repo = self._scratch_repo()
        self._write(repo, "scripts/new.py", "")
        self.assertIn("scripts/new.py", self._listed(repo))

    def test_ignored_python_is_excluded(self):
        repo = self._scratch_repo()
        self._write(repo, ".gitignore", "build/\n")
        self._write(repo, "build/generated.py", "")
        self._write(repo, "scripts/real.py", "")
        listed = self._listed(repo)
        self.assertIn("scripts/real.py", listed)
        self.assertNotIn("build/generated.py", listed)

    # -- the real repository ------------------------------------------------

    def test_the_repository_enumerates_its_expected_python_sources(self):
        # Pins the actual set. A new Python source is meant to be noticed
        # here, so this list is a deliberate tripwire rather than an
        # over-broad assertion.
        self.assertEqual(
            dev.python_sources(),
            [
                ".githooks/pre-push",
                "components/espidfcpp/tests/wifi_ap_death/test.py",
                "components/hal/tests/esp_timer/board/test.py",
                "components/simulator/exe/wifi_hwsim/test.py",
                "scripts/clion_manual_test.py",
                "scripts/dev.py",
                "scripts/donny.py",
                "scripts/gcc_analyzer.py",
                "scripts/on_target_driver.py",
                "scripts/pre_push_hook.py",
                "scripts/test_dev.py",
                "scripts/test_donny.py",
                "scripts/test_donny_host.py",
                "scripts/test_on_target_driver.py",
                "scripts/test_pre_push_hook.py",
                "unit-tests/unit-tests-esp32/test.py",
            ],
        )

    def test_no_vendored_python_is_enumerated(self):
        # `third_party/sml` and `third_party/json` must never reach the gate.
        for path in dev.python_sources():
            with self.subTest(path=path):
                self.assertFalse(dev._is_vendored_path(path), path)


class PycodestyleGateTests(unittest.TestCase):
    """`pycodestyle` is wired into CI."""

    def test_command_is_registered_and_documented(self):
        self.assertIn("pycodestyle", dev.COMMANDS)
        self.assertIs(dev.COMMANDS["pycodestyle"], dev.cmd_pycodestyle)
        self.assertTrue((dev.cmd_pycodestyle.__doc__ or "").strip())

    def test_command_runs_in_the_container(self):
        # pycodestyle is installed in the dev image, not on the host.
        source = (dev.REPO_ROOT / "scripts" / "dev.py").read_text()
        body = source.split("def cmd_pycodestyle", 1)[1].split("\ndef ", 1)[0]
        self.assertIn("change_to_container()", body)

    def test_ci_runs_pycodestyle_before_the_build(self):
        # It needs no compile database, so there is no reason to wait for the
        # toolchain: a long line is reported in seconds.
        workflow = (
            dev.REPO_ROOT / ".github" / "workflows" / "ci.yml"
        ).read_text()
        style = workflow.index("python3 ./scripts/dev.py pycodestyle")
        self.assertLess(
            style, workflow.index("python3 ./scripts/dev.py build")
        )

    def test_the_image_installs_pycodestyle(self):
        # The gate would otherwise fail with "No module named pycodestyle".
        dockerfile = (dev.REPO_ROOT / "docker" / "Dockerfile").read_text()
        self.assertIn("pycodestyle==", dockerfile)
        # Pinned, and verified at build time so a bad install fails the build.
        self.assertIn("ARG PYCODESTYLE_VERSION=", dockerfile)
        self.assertIn("pycodestyle --version", dockerfile)


class SelfCheckModuleTests(unittest.TestCase):
    """Sanity check on the module dev.py invokes for `self-check`.

    Also pins `self-check` itself: it is host-only, because inside the
    container none of the decisions this suite pins ever happen (no command
    re-execs itself), so a run there would pass vacuously.
    """

    def test_self_check_modules_include_this_file(self):
        # `SELF_CHECK_MODULES` are dotted module names; they must include
        # this test module so `python3 -m unittest` runs these tests.
        self.assertIn("scripts.test_dev", dev.SELF_CHECK_MODULES)
        self.assertIn(
            "scripts.test_pre_push_hook", dev.SELF_CHECK_MODULES
        )

    def test_self_check_module_files_exist(self):
        for module in dev.SELF_CHECK_MODULES:
            expected = dev.REPO_ROOT / (
                module.replace(".", os.sep) + ".py"
            )
            self.assertTrue(
                os.path.isfile(expected), f"missing {expected}"
            )

    # -- host-only ----------------------------------------------------------

    def test_refuses_to_run_inside_the_container(self):
        # Inside the container none of the decisions the suite pins ever
        # happen (a command never re-execs itself), so a run there would pass
        # vacuously. Fail loudly with a message that says what to run instead.
        calls = []
        original_run, original_in_container = dev.run, dev.is_in_container
        err = io.StringIO()
        try:
            dev.run = lambda cmd, cwd=dev.REPO_ROOT: calls.append(cmd) or 0
            dev.is_in_container = lambda: True
            with redirect_stderr(err):
                rc = dev.cmd_self_check()
        finally:
            dev.run, dev.is_in_container = original_run, original_in_container
        self.assertEqual(rc, 1)
        self.assertEqual(calls, [], "the test suite must not be run")
        message = err.getvalue()
        self.assertIn("refusing to run inside the dev container", message)
        # The message must name the way out: run it on the host, or use the
        # container's own test command instead.
        self.assertIn("./scripts/dev.py self-check", message)
        self.assertIn("./scripts/dev.py test-linux", message)

    def test_runs_the_suite_on_the_host(self):
        calls = []
        original_run, original_in_container = dev.run, dev.is_in_container
        try:
            dev.run = lambda cmd, cwd=dev.REPO_ROOT: calls.append(cmd) or 0
            dev.is_in_container = lambda: False
            self.assertEqual(dev.cmd_self_check(), 0)
        finally:
            dev.run, dev.is_in_container = original_run, original_in_container
        self.assertEqual(
            calls,
            [["python3", "-m", "unittest", "-v", *dev.SELF_CHECK_MODULES]],
        )

    def test_self_check_never_hops_into_the_container(self):
        # It is host-only by design, so it must not call
        # `change_to_container()` (which would re-exec the suite there).
        source = (dev.REPO_ROOT / "scripts" / "dev.py").read_text()
        body = source.split("def cmd_self_check", 1)[1].split("\ndef ", 1)[0]
        self.assertNotIn("change_to_container()", body)
        self.assertIn("is_in_container()", body)


class DebugPortTests(unittest.TestCase):
    """`debug`'s USB-Serial/JTAG discovery and selection."""

    SERIAL = "A4:CB:8F:D9:83:68"

    def _by_id(self, directory: Path, serial: str,
               tty: str = "ttyACM0") -> Path:
        (directory / tty).touch()
        entry = directory / (
            "usb-Espressif_USB_JTAG_serial_debug_unit_"
            f"{serial}-if00"
        )
        entry.symlink_to(directory / tty)
        return entry

    def test_a_by_id_entry_names_the_tty_and_the_usb_serial(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            self._by_id(directory, self.SERIAL)
            self.assertEqual(
                dev._debug_ports(directory),
                [dev.DebugPort(
                    str(directory / "ttyACM0"),
                    self.SERIAL,
                    "usb-Espressif_USB_JTAG_serial_debug_unit_"
                    f"{self.SERIAL}-if00",
                )],
            )

    def test_other_serial_devices_are_ignored(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            (directory / "ttyUSB0").touch()
            (directory / "usb-FTDI_FT232R_USB_UART_A50285BI-if00-port0") \
                .symlink_to(directory / "ttyUSB0")
            self._by_id(directory, self.SERIAL)
            self.assertEqual(
                [port.serial for port in dev._debug_ports(directory)],
                [self.SERIAL],
            )

    def test_a_missing_directory_means_no_device(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(
                dev._debug_ports(Path(tmp) / "missing"), []
            )

    def test_one_device_is_selected_without_a_variable(self):
        port = dev.DebugPort("/dev/ttyACM0", self.SERIAL, "by-id")
        self.assertEqual(
            dev._select_debug_port(None, [port]), (port, None)
        )

    def test_an_empty_variable_still_auto_detects(self):
        port = dev.DebugPort("/dev/ttyACM0", self.SERIAL, "by-id")
        self.assertEqual(
            dev._select_debug_port("  ", [port]), (port, None)
        )

    def test_the_variable_accepts_the_tty_serial_or_by_id(self):
        port = dev.DebugPort("/dev/ttyACM0", self.SERIAL, "by-id")
        for value in (
            "/dev/ttyACM0",
            self.SERIAL,
            "by-id",
            f"{dev.DEBUG_BY_ID_DIR}/by-id",
        ):
            with self.subTest(value=value):
                self.assertEqual(
                    dev._select_debug_port(value, [port]), (port, None)
                )

    def test_two_devices_without_a_variable_are_listed_and_rejected(self):
        ports = [
            dev.DebugPort("/dev/ttyACM0", "SERIAL-A", "by-id-a"),
            dev.DebugPort("/dev/ttyACM1", "SERIAL-B", "by-id-b"),
        ]
        selected, error = dev._select_debug_port(None, ports)
        self.assertIsNone(selected)
        self.assertIn("2 ESP32 USB-Serial/JTAG devices found", error)
        self.assertIn("set ESP32_DEBUG_PORT", error)
        self.assertIn("/dev/ttyACM0", error)
        self.assertIn("SERIAL-B", error)

    def test_an_unknown_device_lists_what_was_found(self):
        port = dev.DebugPort("/dev/ttyACM0", self.SERIAL, "by-id")
        selected, error = dev._select_debug_port("/dev/ttyUSB1", [port])
        self.assertIsNone(selected)
        self.assertIn("ESP32_DEBUG_PORT=/dev/ttyUSB1", error)
        self.assertIn("/dev/ttyACM0", error)

    def test_no_device_names_the_variable(self):
        selected, error = dev._select_debug_port(None, [])
        self.assertIsNone(selected)
        self.assertIn("no ESP32 USB-Serial/JTAG device", error)
        self.assertIn("ESP32_DEBUG_PORT", error)


class DebugProjectTests(unittest.TestCase):
    """`debug`'s one-ELF project selection."""

    def _project(self, root: Path, relative: str, name: str,
                 target: str) -> Path:
        directory = root / relative
        directory.mkdir(parents=True)
        (directory / "CMakeLists.txt").write_text(
            "include($ENV{IDF_PATH}/tools/cmake/project.cmake)\n"
            f"project({name})\n"
        )
        (directory / "sdkconfig.defaults").write_text(
            f'CONFIG_IDF_TARGET="{target}"\n'
        )
        return directory

    def test_a_single_chip_project_is_selected(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._project(root, "firmware", "firmware", "esp32s3")
            projects = dev._debug_projects(root, root)
            self.assertEqual(len(projects), 1)
            self.assertEqual(
                dev._single_debug_project(projects, root, root),
                (projects[0], None),
            )

    def test_host_projects_do_not_count_as_candidates(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._project(root, "src/firmware", "firmware", "esp32s3")
            self._project(root, "src/host-tests", "host-tests", "linux")
            projects = dev._debug_projects(root, root)
            self.assertEqual(
                [project.name for project in projects], ["firmware"]
            )

    def test_several_projects_are_listed_and_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._project(root, "alpha", "alpha", "esp32s3")
            self._project(root, "beta", "beta", "esp32s3")
            projects = dev._debug_projects(root, root)
            selected, error = dev._single_debug_project(
                projects, root, root
            )
            self.assertIsNone(selected)
            self.assertIn("2 ESP-IDF projects found", error)
            self.assertIn("  alpha  (alpha)", error)
            self.assertIn("  beta  (beta)", error)

    def test_no_project_is_an_error_not_an_empty_selection(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            selected, error = dev._single_debug_project([], root, root)
            self.assertIsNone(selected)
            self.assertIn("no ESP-IDF project", error)

    def test_the_elf_lives_in_the_build_tree(self):
        project = dev.Project(Path("/repo/mcgowan"), "mcgowan", "esp32s3")
        self.assertEqual(
            dev._project_elf(project),
            Path("/repo/mcgowan/build_esp32s3/mcgowan.elf"),
        )


class IdfPortTests(unittest.TestCase):
    """`ESP32_PORT` reaching `idf.py` as `-p`."""

    def test_unset_or_blank_means_no_port(self):
        self.assertIsNone(dev._configured_port({}))
        self.assertIsNone(dev._configured_port({"ESP32_PORT": "  "}))

    def test_the_value_is_used_verbatim(self):
        self.assertEqual(
            dev._configured_port({"ESP32_PORT": "/dev/ttyUSB0"}),
            "/dev/ttyUSB0",
        )

    def test_idf_names_the_port_before_the_project(self):
        self.assertEqual(
            dev._idf("mcgowan", "build_esp32s3", "flash",
                     port="/dev/ttyUSB0"),
            ["idf.py", "-p", "/dev/ttyUSB0", "-C", "mcgowan",
             "-B", "mcgowan/build_esp32s3", "flash"],
        )

    def test_idf_without_a_port_is_unchanged(self):
        self.assertEqual(
            dev._idf("mcgowan", "build_esp32s3", "monitor"),
            ["idf.py", "-C", "mcgowan", "-B", "mcgowan/build_esp32s3",
             "monitor"],
        )


class DebugDirectoryTests(unittest.TestCase):
    """`debug`'s directory resolution and gdb/OpenOCD argv."""

    def test_no_argument_uses_the_caller_working_directory(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            cwd = root / "mcgowan"
            cwd.mkdir()
            path, error = dev._debug_directory(None, cwd, root)
            self.assertEqual((path, error), (cwd.resolve(), None))

    def test_a_relative_argument_is_resolved_from_the_caller(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "mcgowan").mkdir()
            path, error = dev._debug_directory("mcgowan", root, root)
            self.assertEqual((path, error), ((root / "mcgowan").resolve(),
                                             None))

    def test_a_directory_outside_the_repository_is_an_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "repo"
            outside = Path(tmp) / "elsewhere"
            root.mkdir()
            outside.mkdir()
            path, error = dev._debug_directory(str(outside), root, root)
            self.assertIsNone(path)
            self.assertIn("outside the repository", error)

    def test_the_gdb_tool_follows_the_target_architecture(self):
        self.assertEqual(
            dev._debug_gdb_tool("esp32s3"), "xtensa-esp32s3-elf-gdb"
        )
        self.assertEqual(dev._debug_gdb_tool("esp32"), "xtensa-esp32-elf-gdb")
        self.assertEqual(
            dev._debug_gdb_tool("esp32c6"), "riscv32-esp-elf-gdb"
        )

    def test_openocd_selects_the_board_by_usb_serial(self):
        self.assertEqual(
            dev._debug_openocd_command("esp32s3", "AA:BB"),
            ["openocd", "-f", "board/esp32s3-builtin.cfg",
             "-c", "adapter serial AA:BB",
             "-c", "gdb_memory_map disable"],
        )

    def test_the_server_script_stops_at_app_main_and_detaches(self):
        command = dev._debug_server_gdb_command(
            "xtensa-esp32s3-elf-gdb", Path("/repo/mcgowan/build/mcgowan.elf")
        )
        self.assertEqual(command[0], "xtensa-esp32s3-elf-gdb")
        self.assertIn("-batch", command)
        self.assertIn("/repo/mcgowan/build/mcgowan.elf", command)
        self.assertIn("monitor reset halt", command)
        self.assertIn("thbreak app_main", command)
        self.assertIn("continue", command)
        self.assertIn("detach", command)

    def test_the_interactive_session_uses_the_generated_gdbinit(self):
        self.assertEqual(
            dev._debug_gdb_command(
                "xtensa-esp32s3-elf-gdb",
                Path("/repo/app.elf"),
                Path("/repo/build/gdbinit/gdbinit"),
            ),
            ["xtensa-esp32s3-elf-gdb", "-x",
             "/repo/build/gdbinit/gdbinit"],
        )

    def test_without_gdbinit_the_same_stop_is_reproduced(self):
        command = dev._debug_gdb_command(
            "xtensa-esp32s3-elf-gdb", Path("/repo/app.elf"), None
        )
        self.assertIn("/repo/app.elf", command)
        self.assertIn("monitor reset halt", command)
        self.assertIn("thbreak app_main", command)
        self.assertIn("continue", command)
        self.assertNotIn("detach", command)

    def test_the_generated_gdbinit_is_found_beside_the_elf(self):
        with tempfile.TemporaryDirectory() as tmp:
            elf = Path(tmp) / "build" / "app.elf"
            elf.parent.mkdir()
            self.assertIsNone(dev._project_gdbinit(elf))
            (elf.parent / "gdbinit").mkdir()
            (elf.parent / "gdbinit" / "gdbinit").write_text("")
            self.assertEqual(
                dev._project_gdbinit(elf),
                elf.parent / "gdbinit" / "gdbinit",
            )


class DebugListeningPortTests(unittest.TestCase):
    """The socket-table check that replaces probing OpenOCD's gdb port."""

    HEADER = "  sl  local_address rem_address   st tx_queue rx_queue\n"

    def _net_dir(self, directory: Path, tcp: str, tcp6: str = "") -> Path:
        (directory / "tcp").write_text(self.HEADER + tcp)
        (directory / "tcp6").write_text(self.HEADER + tcp6)
        return directory

    def test_a_listening_socket_is_found(self):
        with tempfile.TemporaryDirectory() as tmp:
            net = self._net_dir(
                Path(tmp),
                "   0: 00000000:0D05 00000000:0000 0A 00000000:0"
                "0000000 00:00000000 00000000 1000 0 1\n",
            )
            self.assertTrue(dev._port_is_listening(3333, net))

    def test_another_state_is_not_listening(self):
        with tempfile.TemporaryDirectory() as tmp:
            net = self._net_dir(
                Path(tmp),
                "   0: 00000000:0D05 00000000:0000 01 00000000:0"
                "0000000 00:00000000 00000000 1000 0 1\n",
            )
            self.assertFalse(dev._port_is_listening(3333, net))

    def test_a_different_port_is_not_a_match(self):
        with tempfile.TemporaryDirectory() as tmp:
            net = self._net_dir(
                Path(tmp),
                "   0: 00000000:1F90 00000000:0000 0A 00000000:0"
                "0000000 00:00000000 00000000 1000 0 1\n",
            )
            self.assertFalse(dev._port_is_listening(3333, net))

    def test_ipv6_sockets_count(self):
        with tempfile.TemporaryDirectory() as tmp:
            net = self._net_dir(
                Path(tmp),
                "",
                "   0: 00000000000000000000000000000000:0D05 "
                "00000000000000000000000000000000:0000 0A 00000000:0"
                "0000000 00:00000000 00000000 1000 0 1\n",
            )
            self.assertTrue(dev._port_is_listening(3333, net))

    def test_a_missing_socket_table_is_not_listening(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertFalse(dev._port_is_listening(3333, Path(tmp)))


class DebugArgumentTests(unittest.TestCase):
    """`debug`'s flags, including last-one-wins pairs."""

    def parse(self, *arguments: str):
        return dev._build_parser().parse_args(["debug", *arguments])

    def test_the_defaults_flash_without_building(self):
        args = self.parse()
        self.assertFalse(args.build)
        self.assertTrue(args.flash)
        self.assertFalse(args.server)
        self.assertIsNone(args.directory)

    def test_the_last_build_flag_wins(self):
        self.assertFalse(self.parse("--build", "--no-build").build)
        self.assertTrue(self.parse("--no-build", "--build").build)

    def test_the_last_flash_flag_wins(self):
        self.assertFalse(self.parse("--flash", "--no-flash").flash)
        self.assertTrue(self.parse("--no-flash", "--flash").flash)

    def test_the_server_flag_and_directory_are_taken(self):
        args = self.parse("--server", "mcgowan")
        self.assertTrue(args.server)
        self.assertEqual(args.directory, "mcgowan")


class IdeConfigurationTests(unittest.TestCase):
    """The generated CLion and checked-in VS Code debug configurations."""

    def test_the_clion_server_configuration_starts_the_command(self):
        import xml.etree.ElementTree as ET

        filename = dev._clion_run_config_filename("debug: mcgowan")
        content = dev._clion_run_config_map(dev.REPO_ROOT)[filename]
        configuration = ET.fromstring(content).find("configuration")
        options = {
            option.get("name"): option.get("value")
            for option in configuration.findall("option")
        }
        self.assertEqual(configuration.get("type"), "ShConfigurationType")
        self.assertEqual(configuration.get("name"), "debug: mcgowan")
        self.assertEqual(
            options["SCRIPT_TEXT"],
            "python3 scripts/dev.py debug --server mcgowan",
        )

    def test_vscode_attaches_to_the_debug_port(self):
        launch = json.loads(
            (dev.REPO_ROOT / ".vscode" / "launch.json").read_text()
        )
        configuration = launch["configurations"][0]
        self.assertEqual(configuration["type"], "cppdbg")
        self.assertEqual(
            configuration["miDebuggerServerAddress"],
            f"localhost:{dev.DEBUG_GDB_PORT}",
        )
        self.assertEqual(
            configuration["miDebuggerPath"], dev._debug_gdb_tool("esp32s3")
        )
        self.assertTrue(
            configuration["program"].endswith(
                "/mcgowan/build_esp32s3/mcgowan.elf"
            )
        )

    def test_the_vscode_task_starts_the_server(self):
        tasks = json.loads(
            (dev.REPO_ROOT / ".vscode" / "tasks.json").read_text()
        )
        self.assertEqual(
            tasks["tasks"][0]["command"],
            "./scripts/dev.py debug --server mcgowan",
        )


class SerialConflictTests(unittest.TestCase):
    """The hint printed when a serial device is already in use."""

    def test_the_hint_names_each_session_and_how_to_end_it(self):
        hint = dev._serial_conflict_hint("/dev/ttyACM0")
        self.assertIn("/dev/ttyACM0", hint)
        self.assertIn("quit", hint)
        self.assertIn("Ctrl+]", hint)
        self.assertIn("Ctrl+C", hint)

    def test_without_a_known_port_it_still_explains_the_conflict(self):
        self.assertIn("serial port", dev._serial_conflict_hint(None))

    def test_a_failed_flash_prints_the_hint(self):
        firmware = dev.REPO_ROOT / dev.FIRMWARE_DIR
        selected = dev.FlashBinary(
            firmware,
            firmware / dev.FW_BUILD_DIR,
            "esp32s3",
            firmware / dev.FW_BUILD_DIR / "mcgowan.elf",
        )
        patches = (
            mock.patch.object(
                dev, "_flash_command_selection", return_value=selected
            ),
            mock.patch.object(dev, "change_to_container"),
            mock.patch.object(dev, "run", return_value=1),
            mock.patch.object(
                dev, "_configured_port", return_value="/dev/ttyACM0"
            ),
        )
        for patch in patches:
            patch.start()
            self.addCleanup(patch.stop)
        with (
            redirect_stdout(io.StringIO()),
            redirect_stderr(io.StringIO()) as stderr,
        ):
            self.assertEqual(dev.cmd_flash(), 1)
        self.assertIn("Ctrl+]", stderr.getvalue())


class CiSkipPredicateTests(unittest.TestCase):
    """The pure "may CI skip?" rule used by `ci-skip`."""

    def test_markdown_only_skips(self):
        self.assertTrue(dev.ci_irrelevant_only(["doc/Developer.md"]))

    def test_any_ide_directory_skips(self):
        for path in (
            ".idea/workspace.xml",
            ".clion/.idea/editor.xml",
            ".vscode/settings.json",
        ):
            with self.subTest(path=path):
                self.assertTrue(dev.ci_irrelevant_only([path]))

    def test_the_markdown_suffix_is_case_insensitive(self):
        self.assertTrue(dev.ci_irrelevant_only(["README.MD"]))

    def test_a_source_change_runs_ci(self):
        self.assertFalse(
            dev.ci_irrelevant_only(["components/logic/liblogic/app.cpp"])
        )

    def test_a_workflow_change_runs_ci(self):
        self.assertFalse(
            dev.ci_irrelevant_only([".github/workflows/ci.yml"])
        )

    def test_editor_and_git_config_run_ci(self):
        for path in (".editorconfig", ".gitattributes"):
            with self.subTest(path=path):
                self.assertFalse(dev.ci_irrelevant_only([path]))

    def test_a_mixed_change_runs_ci(self):
        self.assertFalse(dev.ci_irrelevant_only(["README.md", "src/app.c"]))

    def test_an_empty_change_runs_ci(self):
        self.assertFalse(dev.ci_irrelevant_only([]))

    def test_a_directory_prefix_must_be_the_whole_segment(self):
        self.assertFalse(dev.ci_irrelevant_only([".vscode-backup/notes.txt"]))


class CiChangedFilesTests(unittest.TestCase):
    """`_changed_files` reads a scratch repository, never the real one."""

    def _git(self, repo, *args):
        return subprocess.run(
            ("git", *args),
            cwd=repo,
            capture_output=True,
            text=True,
            check=True,
        ).stdout

    def _repo(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        repo = Path(tmp.name)
        self._git(repo, "init", "-q", ".")
        self._git(repo, "config", "user.email", "test@example.com")
        self._git(repo, "config", "user.name", "test")
        return repo

    def _commit(self, repo, relative, content):
        path = repo / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)
        self._git(repo, "add", "-A")
        self._git(repo, "commit", "-q", "-m", relative)
        return self._git(repo, "rev-parse", "HEAD").strip()

    def test_lists_the_files_between_two_commits(self):
        repo = self._repo()
        base = self._commit(repo, "README.md", "one\n")
        head = self._commit(repo, "src/main.c", "int main;\n")
        self.assertEqual(
            dev._changed_files(base, head, root=repo), ["src/main.c"]
        )

    def test_a_zero_base_is_undetermined(self):
        repo = self._repo()
        head = self._commit(repo, "README.md", "one\n")
        self.assertIsNone(dev._changed_files("0" * 40, head, root=repo))

    def test_an_unknown_base_is_undetermined(self):
        repo = self._repo()
        head = self._commit(repo, "README.md", "one\n")
        self.assertIsNone(dev._changed_files("f" * 40, head, root=repo))

    def test_an_empty_diff_is_an_empty_list(self):
        repo = self._repo()
        base = self._commit(repo, "README.md", "one\n")
        self.assertEqual(dev._changed_files(base, base, root=repo), [])


class CiSkipCommandTests(unittest.TestCase):
    """The `ci-skip` GitHub-output contract."""

    def test_a_skippable_change_prints_true_and_succeeds(self):
        with mock.patch.object(
            dev, "_changed_files", return_value=["README.md"]
        ):
            with redirect_stdout(io.StringIO()) as out:
                rc = dev.cmd_ci_skip("base", "head")
        self.assertEqual(rc, 0)
        self.assertEqual(out.getvalue(), "skip_heavy=true\n")

    def test_a_relevant_change_prints_false_and_succeeds(self):
        with mock.patch.object(
            dev, "_changed_files", return_value=["src/main.c"]
        ):
            with redirect_stdout(io.StringIO()) as out:
                rc = dev.cmd_ci_skip("base", "head")
        self.assertEqual(rc, 0)
        self.assertEqual(out.getvalue(), "skip_heavy=false\n")

    def test_an_undetermined_diff_prints_false(self):
        with mock.patch.object(dev, "_changed_files", return_value=None):
            with redirect_stdout(io.StringIO()) as out:
                rc = dev.cmd_ci_skip("base", "head")
        self.assertEqual(rc, 0)
        self.assertEqual(out.getvalue(), "skip_heavy=false\n")

    def test_it_refuses_inside_the_container(self):
        with mock.patch.object(dev, "is_in_container", return_value=True):
            with redirect_stderr(io.StringIO()) as err:
                rc = dev.cmd_ci_skip("base", "head")
        self.assertEqual(rc, 1)
        self.assertIn("host", err.getvalue())

    def test_the_command_is_registered(self):
        self.assertIn("ci-skip", dev.COMMANDS)

    def test_the_parser_requires_a_base_and_a_head(self):
        parser = dev._build_parser()
        args = parser.parse_args(["ci-skip", "--base", "a", "--head", "b"])
        self.assertEqual((args.base, args.head), ("a", "b"))
        with redirect_stderr(io.StringIO()):
            with self.assertRaises(SystemExit):
                parser.parse_args(["ci-skip", "--base", "a"])


class CiSkipWorkflowTests(unittest.TestCase):
    """CI delegates the skip decision to `dev.py ci-skip`."""

    def setUp(self):
        self.workflow = (
            dev.REPO_ROOT / ".github" / "workflows" / "ci.yml"
        ).read_text()

    def test_the_workflow_calls_the_shared_command(self):
        self.assertIn("python3 ./scripts/dev.py ci-skip", self.workflow)

    def test_the_old_inline_filter_is_gone(self):
        self.assertNotIn("docs_only", self.workflow)

    def test_every_expensive_step_is_guarded(self):
        # Nine steps follow the detector: pull, submodules, self-check,
        # pycodestyle, format-check, build, analyzer, clang-tidy, and tests.
        self.assertEqual(
            self.workflow.count(
                "steps.changes.outputs.skip_heavy != 'true'"
            ),
            9,
        )


if __name__ == "__main__":
    unittest.main()
