#!/usr/bin/env python3
"""Run the opt-in hwsim integration in normal and AP-death modes.

This is a manual, privileged check: run it through the wifi profile so the
container has the network capabilities and host modules:

  ./scripts/dev.py wifi "python3 components/simulator/exe/wifi_hwsim/test.py"

Normal mode must bring the AP and station up and exit 0. Death mode kills
hostapd after readiness and must abort with the monitor's message. The two
runs are independent because the daemons and scratch directory are cleaned
before each mode.
"""

from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import sys

ELF = Path(__file__).resolve().parent / "build_linux" / "wifi_hwsim.elf"
SCRATCH = Path("/tmp/thermo-hwsim")
NORMAL_TIMEOUT_SECONDS = 90
DEATH_TIMEOUT_SECONDS = 60


def cleanup() -> None:
    """Stop leftover daemons and remove the scratch directory."""
    for program in ("hostapd", "wpa_supplicant"):
        subprocess.run(
            ["pkill", "-f", program],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
    shutil.rmtree(SCRATCH, ignore_errors=True)


def run(mode: str, timeout: int) -> subprocess.CompletedProcess[str]:
    environment = os.environ.copy()
    if mode == "death":
        environment["THERMO_HWSIM_AP_DEATH"] = "1"
    else:
        environment.pop("THERMO_HWSIM_AP_DEATH", None)
    print(f"test.py: running {mode} mode")
    return subprocess.run(
        [str(ELF)],
        capture_output=True,
        text=True,
        timeout=timeout,
        env=environment,
        check=False,
    )


def check_normal(result: subprocess.CompletedProcess[str]) -> bool:
    output = result.stdout + result.stderr
    if result.returncode != 0:
        print(f"test.py: normal mode exited {result.returncode}")
        print(output)
        return False
    if "radio up" not in output:
        print("test.py: normal mode did not report the radio up")
        print(output)
        return False
    return True


def check_death(result: subprocess.CompletedProcess[str]) -> bool:
    output = result.stdout + result.stderr
    if result.returncode == 0:
        print("test.py: death mode exited 0 instead of aborting")
        print(output)
        return False
    if "SoftAP stopped unexpectedly" not in output:
        print("test.py: death mode did not report the expected abort")
        print(output)
        return False
    return True


def main() -> int:
    if not ELF.is_file():
        print(
            f"test.py: missing {ELF}; build wifi_hwsim first",
            file=sys.stderr,
        )
        return 1

    try:
        cleanup()
        if not check_normal(run("normal", NORMAL_TIMEOUT_SECONDS)):
            return 1
        cleanup()
        if not check_death(run("death", DEATH_TIMEOUT_SECONDS)):
            return 1
    except subprocess.TimeoutExpired as error:
        print(f"test.py: {error.cmd[0]} timed out", file=sys.stderr)
        return 1
    finally:
        cleanup()

    print("test.py: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
