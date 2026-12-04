#!/usr/bin/env python3
"""Flash the ESP32-S3 and run the consolidated on-target test suite.

A board cannot report an exit status to the host, so the executable prints a
sentinel after Unity finishes and this driver watches the serial log for it:

  * `idf.py flash` runs first; a failed flash ends the run immediately;
  * the run is bounded by `TIMEOUT_SECONDS` (120 s);
  * exit status is 0 only after the passing sentinel, and non-zero for a
    failing sentinel, a fatal firmware error (panic, stack overflow), or a
    timeout.

The serial loop is shared with the other on-target drivers in
`scripts/on_target_driver.py`.

Run it inside the dev container, either through
`./scripts/dev.py test-esp32 unit-tests/unit-tests-esp32` or from this
directory with `python3 test.py`.
"""

from __future__ import annotations

import argparse
from pathlib import Path
import sys

# `scripts/on_target_driver.py` holds the shared serial loop; find the
# repository root so the import works from any caller's cwd.
_SCRIPTS_DIR = next(
    (
        parent / "scripts"
        for parent in Path(__file__).resolve().parents
        if (parent / "scripts" / "on_target_driver.py").is_file()
    ),
    None,
)
if _SCRIPTS_DIR is None:  # pragma: no cover - a moved driver is a bug
    raise SystemExit("test.py: cannot find scripts/on_target_driver.py")
sys.path.insert(0, str(_SCRIPTS_DIR))

from on_target_driver import (  # noqa: E402
    find_port,
    flash,
    have_pyserial,
    run_capture,
)

BUILD_DIR = "build_esp32s3"
TIMEOUT_SECONDS = 120
PASS_SENTINEL = "UNIT_TESTS_ESP32: PASS"
FAIL_SENTINEL = "UNIT_TESTS_ESP32: FAIL"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--port",
        help="serial device (default: ESP32_PORT, else auto-detect)",
    )
    args = parser.parse_args()

    if not have_pyserial():
        print(
            "test.py: pyserial is missing; run inside the dev container",
            file=sys.stderr,
        )
        return 1

    project_dir = Path(__file__).resolve().parent
    port = args.port or find_port()
    if port is None:
        print(
            "test.py: no ESP32 serial port found; set ESP32_PORT",
            file=sys.stderr,
        )
        return 1

    if not flash(project_dir, port, BUILD_DIR):
        print("test.py: idf.py flash failed", file=sys.stderr)
        return 1
    return run_capture(port, PASS_SENTINEL, FAIL_SENTINEL, TIMEOUT_SECONDS)


if __name__ == "__main__":
    sys.exit(main())
