#!/usr/bin/env python3
"""Serial driver shared by the on-target Unity test suites.

A board cannot report an exit status, so each suite prints a pass/fail
sentinel after Unity finishes and its `test.py` watches the serial log for
it. This module owns what both drivers would otherwise copy: find the port,
flash the project, and read the log.

A fatal firmware error is itself a failure. The ESP-IDF panic handler prints
a marker such as `***ERROR*** A stack overflow in task main has been
detected.` and then reboots the chip. The restarted suite could later print
a pass sentinel, so the driver must stop at the panic instead of waiting for
one; see `is_fatal`.
"""

from __future__ import annotations

import os
from pathlib import Path
import subprocess
import sys
import time

try:
    import serial
    from serial.tools import list_ports
except ImportError:  # pragma: no cover - the dev image ships pyserial
    serial = None
    list_ports = None

BAUD_RATE = 115200

# USB vendor ID of the ESP32-S3's built-in USB-serial/JTAG bridge.
ESPRESSIF_VID = 0x303A

# Prefixes of ESP-IDF's panic-handler output. Matched at the start of a
# line so an assertion message that merely mentions one cannot trip it.
FATAL_PREFIXES = (
    "***ERROR***",
    "Guru Meditation Error",
    "abort() was called",
    "assert failed",
    "CPU halted",
    "Backtrace:",
)


def have_pyserial() -> bool:
    """Whether pyserial was importable."""
    return serial is not None


def find_port() -> str | None:
    """The serial device: `ESP32_PORT`, else the first Espressif port."""
    configured = os.environ.get("ESP32_PORT")
    if configured:
        return configured
    if list_ports is None:
        return None
    for port in list_ports.comports():
        if port.vid == ESPRESSIF_VID:
            return port.device
    return None


def flash(project_dir: Path, port: str, build_dir: str) -> bool:
    """Run `idf.py flash`; return whether it succeeded."""
    command = [
        "idf.py",
        "-B",
        str(project_dir / build_dir),
        "-p",
        port,
        "flash",
    ]
    print(command, flush=True)
    result = subprocess.run(command, cwd=project_dir, check=False)
    return result.returncode == 0


def is_fatal(text: str) -> bool:
    """Whether a serial line is the ESP-IDF panic handler reporting a crash."""
    stripped = text.lstrip()
    return stripped.startswith(FATAL_PREFIXES)


def run_capture(
    port: str,
    pass_sentinel: str,
    fail_sentinel: str,
    timeout_seconds: float,
    expect_fatal: str | None = None,
) -> int:
    """Reset the board, then read until a sentinel, a panic, or the deadline.

    In normal mode, returns 0 for the pass sentinel and 1 for the fail
    sentinel, a fatal firmware error, an unopenable port, or the deadline. A
    fatal line wins over a sentinel on the same line, so a restarted suite
    cannot turn a crash into a pass.

    With `expect_fatal`, the run succeeds only when a fatal line contains that
    text. Any other fatal line, a pass sentinel (meaning the expected abort
    never fired), the fail sentinel, or the deadline fails. This is the death
    tests' mode.
    """
    if serial is None:
        print(
            "test.py: pyserial is missing; run inside the dev container",
            file=sys.stderr,
        )
        return 1
    try:
        link = serial.Serial(port, BAUD_RATE, timeout=0.2)
    except serial.SerialException as error:
        print(f"test.py: cannot open {port}: {error}", file=sys.stderr)
        return 1

    with link:
        # Pulse reset so the capture starts at boot, not at "already running":
        # `idf.py flash` resets the chip before this port is reopened.
        link.setDTR(False)
        link.setRTS(True)
        time.sleep(0.1)
        link.setRTS(False)

        deadline = time.monotonic() + timeout_seconds
        while time.monotonic() < deadline:
            line = link.readline()
            if not line:
                continue
            text = line.decode(errors="replace").rstrip("\r\n")
            print(text, flush=True)
            if expect_fatal is not None:
                if is_fatal(text):
                    if expect_fatal in text:
                        return 0
                    print(
                        "test.py: unexpected fatal firmware error: "
                        f"{text}",
                        file=sys.stderr,
                        flush=True,
                    )
                    return 1
                if pass_sentinel in text:
                    print(
                        "test.py: the expected fatal error did not appear",
                        file=sys.stderr,
                        flush=True,
                    )
                    return 1
                if fail_sentinel in text:
                    return 1
                continue
            if is_fatal(text):
                print(
                    f"test.py: fatal firmware error: {text}",
                    file=sys.stderr,
                    flush=True,
                )
                return 1
            if pass_sentinel in text:
                return 0
            if fail_sentinel in text:
                return 1

    print(
        f"test.py: no result within {timeout_seconds} seconds",
        file=sys.stderr,
    )
    return 1
