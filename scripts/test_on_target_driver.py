#!/usr/bin/env python3
"""Host-side tests for `scripts/on_target_driver.py`.

Run with `scripts/dev.py self-check`. The real serial link needs a board, so
the panic rule and the capture loop are exercised against a fake `serial`
module; no hardware or third-party dependency is used.
"""

from __future__ import annotations

from contextlib import redirect_stderr, redirect_stdout
import io
from pathlib import Path
import sys
import unittest
from unittest import mock

SCRIPTS_DIR = Path(__file__).resolve().parent
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import on_target_driver  # noqa: E402


class FatalLineTests(unittest.TestCase):
    """`is_fatal` — the panic-handler lines that must end the run."""

    def test_stack_overflow_is_fatal(self):
        self.assertTrue(
            on_target_driver.is_fatal(
                "***ERROR*** A stack overflow in task main has been "
                "detected."
            )
        )

    def test_guru_meditation_is_fatal(self):
        self.assertTrue(
            on_target_driver.is_fatal(
                "Guru Meditation Error: Core  0 panic'ed (LoadProhibited)."
            )
        )

    def test_abort_is_fatal(self):
        self.assertTrue(
            on_target_driver.is_fatal(
                "abort() was called at PC 0x400d1234 on core 0"
            )
        )

    def test_an_assert_failure_is_fatal(self):
        self.assertTrue(
            on_target_driver.is_fatal(
                "assert failed: file.c:42 (condition)"
            )
        )

    def test_unity_output_is_not_fatal(self):
        for line in (
            "UNIT_TESTS_ESP32: PASS",
            "./main/test_x.cpp:12:case:PASS",
            "3 Tests 0 Failures 0 Ignored",
            "FAIL",
        ):
            self.assertFalse(on_target_driver.is_fatal(line), line)

    def test_a_marker_must_start_the_line(self):
        self.assertFalse(
            on_target_driver.is_fatal(
                "the case logged ***ERROR*** but recovered"
            )
        )


class _FakeLink:
    """The parts of `serial.Serial` that `run_capture` uses."""

    def __init__(self, lines):
        self.lines = list(lines)

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        return False

    def setDTR(self, value):
        pass

    def setRTS(self, value):
        pass

    def readline(self):
        return self.lines.pop(0) if self.lines else b""


class _FakeSerialModule:
    """A stand-in for pyserial, replaying the given lines."""

    class SerialException(Exception):
        pass

    def __init__(self, lines):
        self.lines = lines

    def Serial(self, port, baud, timeout):
        return _FakeLink(self.lines)


class CaptureTests(unittest.TestCase):
    """`run_capture` — the exit status the drivers return."""

    def run_capture(self, lines, timeout=5.0, expect_fatal=None):
        fake = _FakeSerialModule(lines)
        with mock.patch.object(on_target_driver, "serial", fake):
            with redirect_stdout(io.StringIO()), redirect_stderr(
                io.StringIO()
            ):
                return on_target_driver.run_capture(
                    "fake",
                    "SUITE: PASS",
                    "SUITE: FAIL",
                    timeout,
                    expect_fatal=expect_fatal,
                )

    def test_a_pass_sentinel_succeeds(self):
        self.assertEqual(self.run_capture([b"SUITE: PASS\n"]), 0)

    def test_a_fail_sentinel_fails(self):
        self.assertEqual(self.run_capture([b"SUITE: FAIL\n"]), 1)

    def test_a_panic_fails_before_a_later_pass(self):
        lines = [
            b"***ERROR*** A stack overflow in task main has been "
            b"detected.\n",
            b"SUITE: PASS\n",
        ]
        self.assertEqual(self.run_capture(lines), 1)

    def test_a_panic_line_is_printed_to_the_log(self):
        lines = [b"***ERROR*** A stack overflow in task main has been "
                 b"detected.\n"]
        fake = _FakeSerialModule(lines)
        out = io.StringIO()
        with mock.patch.object(on_target_driver, "serial", fake):
            with redirect_stdout(out), redirect_stderr(io.StringIO()):
                on_target_driver.run_capture(
                    "fake", "SUITE: PASS", "SUITE: FAIL", 5.0
                )
        self.assertIn("stack overflow", out.getvalue())

    def test_no_output_times_out(self):
        self.assertEqual(self.run_capture([], timeout=0.0), 1)

    def test_the_expected_fatal_line_succeeds(self):
        line = (
            b"assert failed: wifi.cpp:42 "
            b"(the SoftAP stopped unexpectedly)\n"
        )
        self.assertEqual(
            self.run_capture(
                [line], expect_fatal="SoftAP stopped unexpectedly"
            ),
            0,
        )

    def test_an_unexpected_fatal_line_fails(self):
        line = b"assert failed: other.cpp:7 (something else)\n"
        self.assertEqual(
            self.run_capture(
                [line], expect_fatal="SoftAP stopped unexpectedly"
            ),
            1,
        )

    def test_a_pass_sentinel_without_a_fatal_line_fails(self):
        self.assertEqual(
            self.run_capture(
                [b"SUITE: PASS\n"],
                expect_fatal="SoftAP stopped unexpectedly",
            ),
            1,
        )

    def test_the_expected_fatal_times_out_without_a_line(self):
        self.assertEqual(
            self.run_capture(
                [], timeout=0.0, expect_fatal="SoftAP stopped unexpectedly"
            ),
            1,
        )


if __name__ == "__main__":
    unittest.main()
