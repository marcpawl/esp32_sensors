#!/usr/bin/env python3
"""Flash and run the on-target SoftAP death test.

The project starts a real AP, waits for readiness, then stops the driver
behind the wrapper's back. Success is a fatal firmware error that contains
the monitor's message; an unrelated crash, a missing abort, or a timeout is a
failure.

Run it through `./scripts/dev.py test-esp32
components/espidfcpp/tests/wifi_ap_death`.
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
TIMEOUT_SECONDS = 60
PASS_SENTINEL = "WIFI_AP_DEATH: PASS"
FAIL_SENTINEL = "WIFI_AP_DEATH: NO ABORT"
EXPECTED_FATAL = "SoftAP stopped unexpectedly"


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
    return run_capture(
        port,
        PASS_SENTINEL,
        FAIL_SENTINEL,
        TIMEOUT_SECONDS,
        expect_fatal=EXPECTED_FATAL,
    )


if __name__ == "__main__":
    sys.exit(main())
