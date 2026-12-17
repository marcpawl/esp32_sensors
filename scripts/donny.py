#!/usr/bin/env python3
"""Interactive console for the `donny` linux-emulated application.

Two launch modes, dispatched on the dev-container marker:

- Inside the dev container: starts `donny.elf` (stub driver) directly.
- Outside it, on a real-Linux host (Linux Mint): starts the HWSIM
  variant `donny_hwsim.elf` in the privileged `donny-wifi` compose
  service, whose virtual radios carry the station association while
  IP traffic leaves via the host network. Host networking binds port
  8080 itself, so stop the long-running dev container first
  (`scripts/dev.py down`). WSL under Docker Desktop is refused: its
  containers cannot see the hwsim radios or bind host port 8080.

Both modes talk to the ELF's line-based JSON console protocol and let
you inspect and change the simulated board model with tab-completed
commands.

Usage:
    scripts/donny.py [--new-nvs]

`--new-nvs` erases the NVS partition in donny's flash image before the
first launch, so the board starts from a first-boot state.

The simulator prints each state response as `MODEL <json>` on stdout.

The console is a curses-based TUI with four panes:
  - Board (left, top, 25%): live view of the most recent simulator model.
  - Settings (middle, top, 25%): formatted JSON staged for `send`.
  - Console (right, top, 50%): text received from the simulator, with JSON
    sent to it echoed in reverse video. The last 500 lines are kept and
    can be scrolled with a scroll bar.
  - Commands (bottom, 5 lines): prompt `] ` and command/status messages.

Every Console-pane line of the session is appended to a timestamped log in
`<repo>/logs/YYYYMMDDHHMM.log`, created at startup in local time.

"""

from __future__ import annotations

import argparse
import curses
from datetime import datetime
import json
import os
import platform
import queue
import shlex
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path
from typing import NoReturn, TextIO


REPO_ROOT = Path(__file__).resolve().parents[1]
DONNY_ELF = REPO_ROOT / "components/simulator/exe/donny/build_linux/donny.elf"
DONNY_HWSIM_ELF = (
    REPO_ROOT
    / "components/simulator/exe/donny_hwsim/build_linux/donny_hwsim.elf"
)
# Container-side paths inside the donny-wifi service, where the compose
# bind mount puts this checkout at /project.
CONTAINER_HWSIM_ELF = (
    "/project/components/simulator/exe/donny_hwsim/build_linux/"
    "donny_hwsim.elf"
)
CONTAINER_HWSIM_FLASH = (
    "/project/components/simulator/exe/donny_hwsim/build_linux/"
    "donny_hwsim_flash.bin"
)
DEV_CONTAINER_MARKER = Path("/etc/esp32-sensors-dev-container")
MODEL_PREFIX = "MODEL "
CONSOLE_HISTORY = 500
LOG_DIR = REPO_ROOT / "logs"
LOG_NAME_FORMAT = "%Y%m%d%H%M"
LOG_LINE_TIME_FORMAT = "%H:%M:%S"
# Mirrors hal_stub::kDs18b20StubCapacity and
# hardware_config::onewire_max_sensors.
SENSOR_CAPACITY = 3
HEX_DIGITS = "0123456789abcdefABCDEF"
TEMPERATURE_MIN_CENTI = -32768
TEMPERATURE_MAX_CENTI = 32767

# donny.elf keeps its emulated flash beside itself; the driver uses the same
# file so `--new-nvs` erases what the next launch will read. The environment
# variable is the compile-time default's override in `flash_image.cpp`.
FLASH_FILE_NAME = "donny_flash.bin"
HWSIM_FLASH_FILE_NAME = "donny_hwsim_flash.bin"
FLASH_FILE_ENV = "DONNY_FLASH_FILE"

# On-flash partition table (see `esp_partition_info_t`): 32-byte packed
# records at PARTITION_TABLE_OFFSET, terminated by a non-magic entry.
PARTITION_TABLE_OFFSET = 0x8000
PARTITION_ENTRY_FORMAT = "<HBBII16sI"
PARTITION_ENTRY_SIZE = struct.calcsize(PARTITION_ENTRY_FORMAT)
PARTITION_MAGIC = 0x50AA
PARTITION_TYPE_DATA = 0x01
PARTITION_SUBTYPE_DATA_NVS = 0x02
ERASE_CHUNK = 4096


def in_container() -> bool:
    """Return True when running inside the dev container."""
    return DEV_CONTAINER_MARKER.exists()


def is_wsl(kernel_release: str, environ: dict[str, str]) -> bool:
    """Return True when the host is WSL2 (a Microsoft kernel). Pure."""
    return "microsoft" in kernel_release.lower() or bool(
        environ.get("WSL_DISTRO_NAME")
    )


def host_mode_argv(root: Path = REPO_ROOT) -> list[str]:
    """Compose argv running donny_hwsim.elf in the donny-wifi service.

    Pure, so host-runnable tests pin it without Docker. The project is
    bind-mounted at /project in the container, hence the absolute ELF
    path; the compose file path is host-side.
    """
    return [
        "docker", "compose", "-f",
        str(root / "docker/docker-compose.yml"),
        "--profile", "donny-wifi", "run", "--rm", "-i", "donny-wifi",
        "bash", "-l", "-c", CONTAINER_HWSIM_ELF,
    ]


def die(message: str, code: int = 1) -> NoReturn:
    """Print an error and exit."""
    print(f"donny.py: {message}", file=sys.stderr)
    raise SystemExit(code)


def flash_image_path(elf: Path) -> Path:
    """The emulated flash image donny.elf uses by default."""
    return elf.parent / FLASH_FILE_NAME


def _child_env(image: Path) -> dict[str, str]:
    """The child's environment, pinning the image the driver erases."""
    return {**os.environ, FLASH_FILE_ENV: str(image)}


def _host_child_env() -> dict[str, str]:
    """Host-mode child's environment.

    The flash path must be the container-side one: the bind mount makes
    it the same file host-side `--new-nvs` erases.
    """
    return {**os.environ, FLASH_FILE_ENV: CONTAINER_HWSIM_FLASH}


def nvs_partition_ranges(image: Path) -> list[tuple[int, int]]:
    """The (offset, size) of every DATA/NVS entry in the image.

    The table comes from the image itself, so the layout is the one donny
    actually uses. Raises ValueError when the table is missing, truncated,
    or has no NVS partition.
    """
    ranges: list[tuple[int, int]] = []
    with image.open("rb") as stream:
        stream.seek(PARTITION_TABLE_OFFSET)
        while True:
            raw = stream.read(PARTITION_ENTRY_SIZE)
            if len(raw) != PARTITION_ENTRY_SIZE:
                raise ValueError("truncated partition table")
            magic, kind, subtype, offset, size, _label, _flags = (
                struct.unpack(PARTITION_ENTRY_FORMAT, raw)
            )
            if magic != PARTITION_MAGIC:
                break
            if (kind == PARTITION_TYPE_DATA
                    and subtype == PARTITION_SUBTYPE_DATA_NVS):
                ranges.append((offset, size))
    if not ranges:
        raise ValueError("no DATA/NVS partition in the image")
    return ranges


def erase_nvs_partitions(image: Path) -> bool:
    """Overwrite every DATA/NVS region with 0xFF.

    Returns False when the image does not exist yet: the next launch creates
    a fresh one, so there is nothing to erase.
    """
    try:
        ranges = nvs_partition_ranges(image)
    except FileNotFoundError:
        return False
    with image.open("r+b") as stream:
        length = os.fstat(stream.fileno()).st_size
        for offset, size in ranges:
            if offset + size > length:
                raise ValueError(
                    f"NVS partition at 0x{offset:x} runs past the image"
                )
            stream.seek(offset)
            remaining = size
            while remaining:
                chunk = min(remaining, ERASE_CHUNK)
                stream.write(b"\xff" * chunk)
                remaining -= chunk
        stream.flush()
        os.fsync(stream.fileno())
    return True


def open_session_log(
    directory: Path = LOG_DIR, now: datetime | None = None
) -> tuple[Path, TextIO]:
    """Create a fresh session log and return (path, stream).

    The name is local time in `LOG_NAME_FORMAT` plus `.log`; an existing
    name gets a numeric suffix instead of being overwritten.
    """
    if now is None:
        now = datetime.now()
    directory.mkdir(parents=True, exist_ok=True)
    base = now.strftime(LOG_NAME_FORMAT)
    index = 0
    while True:
        suffix = "" if index == 0 else f"-{index}"
        candidate = directory / f"{base}{suffix}.log"
        try:
            stream = candidate.open("x", encoding="utf-8")
        except FileExistsError:
            index += 1
            continue
        return candidate, stream


def format_log_time(now: datetime) -> str:
    """Return `HH:MM:SS.mmm` for one log line."""
    milliseconds = now.microsecond // 1000
    return f"{now.strftime(LOG_LINE_TIME_FORMAT)}.{milliseconds:03d}"


class CommandParser(argparse.ArgumentParser):
    """ArgumentParser that raises instead of exiting the process."""

    def exit(self, status: int = 0, message: str | None = None) -> NoReturn:
        if message:
            raise ValueError(message.rstrip())
        raise ValueError("command exited")

    def error(self, message: str) -> NoReturn:
        raise ValueError(message)


def build_parser() -> CommandParser:
    """Build the interactive command parser."""
    parser = CommandParser(prog="", add_help=True)
    subparsers = parser.add_subparsers(dest="command")

    power = subparsers.add_parser(
        "power", help="Stage simulated power state in prepared JSON")
    power.add_argument(
        "state",
        choices=("on", "off"),
        help="Turn the simulated run power on or off",
    )

    subparsers.add_parser("send", help="Send the prepared JSON to donny")

    switch = subparsers.add_parser(
        "switch", help="Stage a switch state in prepared JSON")
    switch.add_argument("name", choices=("config", "run"),
                        help="Which switch to change")
    switch.add_argument("state", choices=("on", "off"),
                        help="Desired switch state")

    sensor = subparsers.add_parser(
        "sensor", help="Stage simulated temperature sensors in prepared JSON")
    sensor_sub = sensor.add_subparsers(dest="sensor_command")
    sensor_sub.add_parser(
        "add", help="Add a sensor").add_argument(
        "number", help="One or two hex digits")
    sensor_sub.add_parser(
        "remove", help="Remove a sensor").add_argument(
        "number", help="One or two hex digits")
    sensor_set = sensor_sub.add_parser(
        "set", help="Set a sensor temperature")
    sensor_set.add_argument("number", help="One or two hex digits")
    sensor_set.add_argument("to", choices=("to",),
                            help="Separator before the temperature")
    sensor_set.add_argument(
        "value", help="Decimal Celsius or 'unknown'")

    no = subparsers.add_parser(
        "no", help="Remove a field from the prepared JSON")
    no_sub = no.add_subparsers(dest="no_target")
    no_sub.add_parser("power", help="Remove power from prepared JSON")
    no_switch = no_sub.add_parser(
        "switch", help="Remove a switch from prepared JSON")
    no_switch.add_argument("name", choices=("config", "run"),
                           help="Which switch to remove")
    no_sub.add_parser("sensors", help="Remove sensors from prepared JSON")

    subparsers.add_parser("show", help="Request the current model")
    subparsers.add_parser("help", help="Show command help")
    subparsers.add_parser("quit", help="Exit the console")
    subparsers.add_parser("exit", help="Exit the console")
    return parser


def render_model(payload: dict) -> str:
    """Format a model/state payload for display.

    Keys are ordered for readability: power first, then config/run switches,
    LEDs, sensors, and the RTC cache, followed by any remaining fields.
    """
    ordered: dict[str, object] = {}
    preferred = (
        "power",
        "switch_config",
        "switch_run",
        "led_red",
        "led_green",
        "leds",
        "sensors",
        "rtc_bssid",
        "rtc_channel",
        "rtc_valid",
        "rtc_ntp_time",
    )
    for key in preferred:
        if key in payload:
            ordered[key] = payload[key]
    for key in sorted(payload):
        if key not in ordered:
            ordered[key] = payload[key]
    return json.dumps(ordered, indent=2)


def normalize_sensor_number(text: str) -> str | None:
    """Return the canonical two-digit uppercase hex number, or None."""
    if not 1 <= len(text) <= 2:
        return None
    if not all(character in HEX_DIGITS for character in text):
        return None
    return f"{int(text, 16):02X}"


def _temperature_centi(text: str) -> int | None:
    """Parse decimal Celsius into centi-degrees, or None if invalid.

    Keep this grammar and range in sync with the simulator console parser:
    optional '-', 0 or [1-9][0-9]*, optional '.' with one or two digits, no
    exponent or leading '+'.
    """
    negative = text.startswith("-")
    body = text[1:] if negative else text
    if not body:
        return None
    whole_text, dot, fraction_text = body.partition(".")
    if not whole_text or not all(
        "0" <= character <= "9" for character in whole_text
    ):
        return None
    if whole_text != "0" and whole_text.startswith("0"):
        return None
    if dot:
        if not 1 <= len(fraction_text) <= 2:
            return None
        if not all("0" <= character <= "9" for character in fraction_text):
            return None
    whole = int(whole_text)
    if whole > 327:
        return None
    fraction = 0
    if dot:
        fraction = int(fraction_text) * (10 if len(fraction_text) == 1 else 1)
    centi = whole * 100 + fraction
    if negative:
        centi = -centi
    if not TEMPERATURE_MIN_CENTI <= centi <= TEMPERATURE_MAX_CENTI:
        return None
    return centi


def parse_sensor_temperature(text: str) -> tuple[bool, float | None]:
    """Parse a decimal temperature or 'unknown'.

    Returns (True, value) on success, where value is None for 'unknown',
    and (False, None) when the text is neither.
    """
    if text == "unknown":
        return True, None
    centi = _temperature_centi(text)
    if centi is None:
        return False, None
    return True, centi / 100


def render_board_segments(
    payload: dict | None,
) -> list[list[tuple[str, int]]]:
    """Return Board-pane lines as (text, curses attribute) segments.

    The model JSON is rendered by `render_model()` unchanged; only the
    two-character operator number field inside each `device_id` value is
    drawn bold.
    """
    if payload is None:
        return [[("(no model yet)", curses.A_NORMAL)]]
    result: list[list[tuple[str, int]]] = []
    marker = '"device_id": "'
    for line in render_model(payload).splitlines():
        start = line.find(marker)
        if start != -1:
            value_start = start + len(marker)
            value_end = line.find('"', value_start)
            if value_end != -1:
                value = line[value_start:value_end]
                fields = value.split(":")
                if len(fields) == 8 and len(fields[6]) == 2:
                    number_start = value_start + sum(
                        len(field) + 1 for field in fields[:6])
                    segments: list[tuple[str, int]] = []
                    if number_start > 0:
                        segments.append(
                            (line[:number_start], curses.A_NORMAL))
                    segments.append(
                        (line[number_start:number_start + 2],
                         curses.A_BOLD))
                    tail = line[number_start + 2:]
                    if tail:
                        segments.append((tail, curses.A_NORMAL))
                    result.append(segments)
                    continue
        result.append([(line, curses.A_NORMAL)])
    return result


class DonnyConsole:
    """Driver for donny.elf with command state."""

    def __init__(
        self,
        elf: Path,
        image: Path | None = None,
        log_stream: TextIO | None = None,
        clock=None,
        host_mode: bool = False,
    ) -> None:
        self.elf = elf
        self.host_mode = host_mode
        self.image = image if image is not None else flash_image_path(elf)
        self.process: subprocess.Popen[str] | None = None
        self.parser = build_parser()
        self.model: dict | None = None
        self.pending: dict = {}
        self.events: queue.Queue[tuple[str, object]] = queue.Queue()
        self.stop_event = threading.Event()
        self.last_message: str | None = None
        self.quiet = False
        self._closing = False
        self._lock = threading.Lock()
        self.auto_restart = False
        # (text, sent) pairs: sent lines are echoed in reverse video.
        self.console_lines: list[tuple[str, bool]] = []
        self.console_total = 0
        self._console_lock = threading.Lock()
        self._log_stream = log_stream
        self._clock = clock if clock is not None else datetime.now

    def _record_console(self, text: str, sent: bool = False) -> None:
        """Append one console line, trimming the oldest beyond the limit."""
        with self._console_lock:
            self.console_lines.append((text, sent))
            self.console_total += 1
            if len(self.console_lines) > CONSOLE_HISTORY:
                del self.console_lines[:-CONSOLE_HISTORY]
            if self._log_stream is not None:
                prefix = "SENT " if sent else ""
                timestamp = format_log_time(self._clock())
                self._log_stream.write(
                    f"{timestamp} {prefix}{text}\n"
                )
                self._log_stream.flush()

    def console_snapshot(self) -> tuple[tuple[str, bool], ...]:
        """Return a stable copy of the transcript for the TUI to render."""
        with self._console_lock:
            return tuple(self.console_lines)

    def console_state(
        self,
    ) -> tuple[int, tuple[tuple[str, bool], ...]]:
        """Return the total recorded line count and the bounded snapshot."""
        with self._console_lock:
            return self.console_total, tuple(self.console_lines)

    def start(self) -> None:
        """Start donny and background I/O readers."""
        self._spawn({})

    def _spawn(self, initial: dict) -> None:
        """Spawn donny process and attach readers."""
        if self.host_mode:
            argv = host_mode_argv()
            env = _host_child_env()
        else:
            argv = [str(self.elf)]
            env = _child_env(self.image)
        process = subprocess.Popen(
            argv,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            bufsize=1,
            env=env,
        )
        with self._lock:
            self.process = process
        assert process.stdout is not None
        assert process.stderr is not None
        threading.Thread(
            target=self._read_stdout,
            args=(process.stdout,),
            daemon=True,
        ).start()
        threading.Thread(
            target=self._read_stderr,
            args=(process.stderr,),
            daemon=True,
        ).start()
        self.send(initial)

    def _read_stdout(self, stream) -> None:
        """Consume protocol output from donny."""
        for raw in stream:
            line = raw.rstrip("\n")
            self._record_console(line)
            if not line.startswith(MODEL_PREFIX):
                continue
            payload_text = line[len(MODEL_PREFIX):]
            try:
                payload = json.loads(payload_text)
            except json.JSONDecodeError:
                message = f"invalid MODEL payload: {payload_text}"
                if not self.quiet:
                    print(message)
                self.events.put(("error", message))
                continue
            self.model = payload
            self._prompt_hint()
            if not self.quiet:
                print(f"MODEL {render_model(payload)}")
            self.events.put(("model", payload))
        if self.auto_restart and not self._closing:
            preserved = self._preserved_state()
            self.model = None
            self.events.put(("restarting", preserved))
            time.sleep(0.2)
            if not self._closing:
                try:
                    self._spawn(preserved)
                    return
                except Exception as exc:
                    self.events.put(
                        ("error", f"restart failed: {exc}")
                    )
        self.stop_event.set()
        self.events.put(("exit", None))

    def _read_stderr(self, stream) -> None:
        """Capture donny/ESP-IDF logs."""
        for raw in stream:
            line = raw.rstrip("\n")
            if line:
                self._record_console(line)
                self.events.put(("log", line))

    def send(self, document: dict) -> None:
        """Send one JSON document line to donny."""
        with self._lock:
            process = self.process
        if process is None or process.stdin is None:
            return
        if process.poll() is not None:
            return
        text = json.dumps(document, separators=(",", ":"))
        try:
            process.stdin.write(text)
            process.stdin.write("\n")
            process.stdin.flush()
        except (BrokenPipeError, OSError, ValueError):
            return
        self._record_console(text, sent=True)

    def _stop_host_containers(self) -> None:
        """Stop any donny-wifi container the compose client left behind.

        Terminating `docker compose run` kills the client but not its
        container (bash waits on the ELF and defers the signal), so
        stop the service's running containers by label and let `--rm`
        remove them as their main processes exit.
        """
        try:
            listing = subprocess.run(
                [
                    "docker", "ps", "-q",
                    "--filter",
                    "label=com.docker.compose.service=donny-wifi",
                    "--filter", "status=running",
                ],
                capture_output=True,
                text=True,
                timeout=10,
                check=False,
            )
            container_ids = listing.stdout.split()
            if container_ids:
                subprocess.run(
                    ["docker", "stop", *container_ids],
                    capture_output=True,
                    text=True,
                    timeout=30,
                    check=False,
                )
        except (OSError, subprocess.TimeoutExpired):
            pass

    def close(self) -> None:
        """Terminate donny and release resources."""
        self._closing = True
        with self._lock:
            process = self.process
        try:
            if process is not None and process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=2)
            if self.host_mode:
                self._stop_host_containers()
        finally:
            with self._console_lock:
                if self._log_stream is not None:
                    self._log_stream.flush()
                    self._log_stream.close()
                    self._log_stream = None

    @staticmethod
    def _protocol_sensor_entries(payload: dict) -> list[dict]:
        """Copy model sensor entries without the derived device_id."""
        sensors = payload.get("sensors", [])
        if not isinstance(sensors, list):
            return []
        entries = []
        for entry in sensors:
            if isinstance(entry, dict) and "number" in entry:
                entries.append({
                    "number": entry["number"],
                    "temperature": entry.get("temperature"),
                })
        return entries

    def _sensor_seed(self) -> list[dict]:
        """Return a copy of the staged sensors, seeded from the last model."""
        if "sensors" in self.pending:
            return [dict(entry) for entry in self.pending["sensors"]]
        model = self.model if isinstance(self.model, dict) else {}
        return self._protocol_sensor_entries(model)

    def _preserved_state(self) -> dict:
        """Return model fields to restore on simulator restart."""
        model = self.model if isinstance(self.model, dict) else {}
        preserved = {}
        for key in (
            "power",
            "switch_config",
            "switch_run",
            "rtc_bssid",
            "rtc_channel",
            "rtc_valid",
            "rtc_ntp_time",
        ):
            if key in model:
                preserved[key] = model[key]
        if "sensors" in model:
            preserved["sensors"] = self._protocol_sensor_entries(model)
        return preserved

    def _prompt_hint(self) -> None:
        """Compatibility hook for tests/REPL integrations."""

    def completion_options(self, buffer: str, begidx: int) -> list[str]:
        """Return completion options for buffer position."""
        before = buffer[:begidx]
        parts = before.split()
        completing_first = not parts or (
            len(parts) == 1 and not before.endswith(" ")
        )
        if completing_first:
            return [
                "power", "send", "switch", "sensor", "no", "show", "help",
                "quit", "exit",
            ]
        if parts[0] == "power":
            return ["on", "off"]
        if parts[0] == "switch":
            if len(parts) == 1 or (
                len(parts) == 2 and not before.endswith(" ")
            ):
                return ["config", "run"]
            return ["on", "off"]
        if parts[0] == "sensor":
            if len(parts) == 1 or (
                len(parts) == 2 and not before.endswith(" ")
            ):
                return ["add", "remove", "set"]
            subcommand = parts[1]
            if subcommand not in ("remove", "set"):
                return []
            if len(parts) == 2 or (
                len(parts) == 3 and not before.endswith(" ")
            ):
                return [
                    entry["number"] for entry in self._sensor_seed()
                ]
            if subcommand == "set":
                if len(parts) == 3 or (
                    len(parts) == 4 and not before.endswith(" ")
                ):
                    return ["to"]
                if len(parts) == 4 or (
                    len(parts) == 5 and not before.endswith(" ")
                ):
                    return ["unknown"]
            return []
        if parts[0] == "no":
            if len(parts) == 1 or (
                len(parts) == 2 and not before.endswith(" ")
            ):
                return ["power", "switch", "sensors"]
            if parts[1] == "switch":
                return ["config", "run"]
            return []
        return []

    def completion_hint(self, buffer: str, begidx: int) -> str | None:
        """Return a help hint for a position with no completions, or None.

        `sensor add` takes a free-form hex number, so there is nothing to
        complete; Tab shows what to type instead of doing nothing.
        """
        parts = buffer[:begidx].split()
        if parts == ["sensor", "add"]:
            return "usage: sensor add NUMBER (one or two hex digits)"
        return None

    def completer(self, text: str, state: int) -> str | None:
        """Readline completer for commands and power states."""
        import readline

        buffer = readline.get_line_buffer()
        begidx = readline.get_begidx()
        options = self.completion_options(buffer, begidx)
        matches = [o for o in options if o.startswith(text)]
        if state < len(matches):
            return matches[state]
        return None

    def _handle_sensor_command(self, args) -> bool:
        """Stage one sensor edit, seeded from the current model when needed."""
        subcommand = getattr(args, "sensor_command", None)
        if subcommand is None:
            self.last_message = (
                "usage: sensor add NUMBER | sensor remove NUMBER | "
                "sensor set NUMBER to VALUE|unknown")
            return True
        number = normalize_sensor_number(args.number)
        if number is None:
            self.last_message = f"invalid sensor number: {args.number}"
            return True
        sensors = self._sensor_seed()
        if subcommand == "add":
            if any(entry["number"] == number for entry in sensors):
                self.last_message = f"sensor {number} is already staged"
                return True
            if len(sensors) >= SENSOR_CAPACITY:
                self.last_message = (
                    f"cannot add more than {SENSOR_CAPACITY} sensors")
                return True
            sensors.append({"number": number, "temperature": None})
            self.pending["sensors"] = sensors
            return True
        if subcommand == "remove":
            remaining = [
                entry for entry in sensors if entry["number"] != number]
            if len(remaining) == len(sensors):
                self.last_message = f"unknown sensor: {number}"
                return True
            self.pending["sensors"] = remaining
            return True
        if subcommand == "set":
            parsed, temperature = parse_sensor_temperature(args.value)
            if not parsed:
                self.last_message = f"invalid temperature: {args.value}"
                return True
            target = next(
                (entry for entry in sensors if entry["number"] == number),
                None)
            if target is None:
                self.last_message = f"unknown sensor: {number}"
                return True
            target["temperature"] = temperature
            self.pending["sensors"] = sensors
            return True
        self.last_message = f"unknown sensor command: {subcommand}"
        return True

    def handle_command(self, line: str) -> bool:
        """Handle one command line. Return False to exit."""
        self.last_message: str | None = None
        try:
            args = self.parser.parse_args(shlex.split(line))
        except ValueError as exc:
            message = str(exc).strip()
            if message and message != "command exited":
                self.last_message = message
                if not self.quiet:
                    print(f"error: {message}")
            return True

        command = args.command
        if command in (None, "show"):
            self.send({})
            return True
        if command in ("quit", "exit"):
            return False
        if command == "help":
            self.last_message = (
                "commands: power send switch sensor no show help quit")
            if not self.quiet:
                print(self.parser.format_help())
            return True
        if command == "power":
            self.pending["power"] = args.state
            return True
        if command == "send":
            self.send(self.pending.copy())
            self.pending.clear()
            self.last_message = "sent"
            return True
        if command == "switch":
            key = f"switch_{args.name}"
            self.pending[key] = args.state
            return True
        if command == "sensor":
            return self._handle_sensor_command(args)
        if command == "no":
            target = getattr(args, "no_target", None)
            if target == "power":
                self.pending.pop("power", None)
            elif target == "switch":
                key = f"switch_{args.name}"
                self.pending.pop(key, None)
            elif target == "sensors":
                self.pending.pop("sensors", None)
            else:
                self.last_message = (
                    "usage: no power | no switch config | no switch run"
                    " | no sensors")
                return True
            return True

        self.last_message = f"unknown command: {command}"
        return True


class DonnyTUI:
    """Curses TUI for the donny console."""

    def __init__(self, stdscr, console: DonnyConsole) -> None:
        self.stdscr = stdscr
        self.console = console
        self.input_buf = ""
        self.status = "Type 'help' for commands. Ctrl-D or 'quit' to exit."
        self.running = True
        self.model_dirty = True
        self.settings_dirty = True
        self.console_dirty = True
        self.command_dirty = True
        self.all_dirty = True
        self._last_model = None
        self._last_pending = None
        self._last_console = None
        self._last_cmd = None
        self._cursor = None
        self.console_follow = True
        self.console_scroll_end: int | None = None

    def _draw_pane(
        self,
        win,
        title: str,
        lines: list[str],
        attributes: list[int] | None = None,
        segments: list[list[tuple[str, int]]] | None = None,
        scrollbar: tuple[int, int] | None = None,
    ) -> None:
        """Draw a bordered pane with title and content lines."""
        win.erase()
        h, w = win.getmaxyx()
        if h < 2 or w < 2:
            win.noutrefresh()
            return
        win.border()
        title_text = f" {title} "
        if w > len(title_text) + 2:
            win.addnstr(0, 2, title_text, w - 4)
        max_lines = h - 2
        max_width = max(0, w - 2)
        if segments is not None:
            for i, line_segments in enumerate(segments[:max_lines]):
                column = 1
                remaining = max_width
                for text, attribute in line_segments:
                    if remaining <= 0:
                        break
                    chunk = text[:remaining]
                    if not chunk:
                        continue
                    win.addnstr(1 + i, column, chunk, remaining, attribute)
                    column += len(chunk)
                    remaining -= len(chunk)
        else:
            for i, line in enumerate(lines[:max_lines]):
                if attributes is None:
                    win.addnstr(1 + i, 1, line, max_width)
                else:
                    win.addnstr(1 + i, 1, line, max_width, attributes[i])
        if scrollbar is not None and w >= 2:
            thumb_start, thumb_end = scrollbar
            for row in range(max(0, thumb_start), min(max_lines, thumb_end)):
                win.addnstr(1 + row, w - 1, " ", 1, curses.A_REVERSE)
        win.noutrefresh()

    def _console_body_rows(self) -> int:
        """Number of visible lines in the Console pane."""
        _, _, top_h, _, _, _, _ = self._layout()
        return max(1, top_h - 2)

    def _console_view(
        self,
        total: int,
        snapshot: tuple[tuple[str, bool], ...],
        body_rows: int,
    ) -> tuple[
        tuple[tuple[str, bool], ...], int, tuple[int, int] | None
    ]:
        """Return the visible slice and scroll bar for the console view.

        The view is anchored by the absolute sequence number just past its
        last visible line, so new output never shifts scrolled-back text.
        """
        ring_start = total - len(snapshot)
        min_end = min(total, ring_start + body_rows)
        if self.console_follow or self.console_scroll_end is None:
            self.console_follow = True
            self.console_scroll_end = None
            end = total
        else:
            end = max(min_end, min(total, self.console_scroll_end))
            if end >= total:
                self.console_follow = True
                self.console_scroll_end = None
                end = total
            else:
                self.console_scroll_end = end
        start = max(ring_start, end - body_rows)
        offset = start - ring_start
        visible = snapshot[offset:offset + body_rows]
        scrollbar = None
        if len(snapshot) > body_rows:
            max_scroll = len(snapshot) - body_rows
            position = start - ring_start
            thumb_rows = max(
                1, round(body_rows * body_rows / len(snapshot))
            )
            travel = body_rows - thumb_rows
            if max_scroll > 0:
                thumb_start = round(travel * position / max_scroll)
            else:
                thumb_start = 0
            scrollbar = (thumb_start, thumb_start + thumb_rows)
        return visible, end, scrollbar

    def _scroll_console(self, delta: int) -> None:
        """Scroll the Console pane by delta lines; positive goes newer."""
        total, snapshot = self.console.console_state()
        body_rows = self._console_body_rows()
        ring_start = total - len(snapshot)
        min_end = min(total, ring_start + body_rows)
        if self.console_follow or self.console_scroll_end is None:
            current_end = total
        else:
            current_end = self.console_scroll_end
        target = max(min_end, min(total, current_end + delta))
        if target >= total:
            self.console_follow = True
            self.console_scroll_end = None
        else:
            self.console_follow = False
            self.console_scroll_end = target
        self.console_dirty = True

    def _layout(self):
        h, w = self.stdscr.getmaxyx()
        bottom_h = 5
        top_h = max(3, h - bottom_h)
        model_w = max(1, w // 4)
        settings_w = max(1, w // 4)
        console_w = max(1, w - model_w - settings_w)
        return (h, w, top_h, model_w, settings_w, console_w, bottom_h)

    def _draw(self, force: bool = False) -> None:
        """Render panes only when their content changes."""
        (h, w, top_h, model_w, settings_w, console_w,
         bottom_h) = self._layout()
        if self.all_dirty or force:
            self.stdscr.clear()
            self.stdscr.noutrefresh()
            self.model_dirty = True
            self.settings_dirty = True
            self.console_dirty = True
            self.command_dirty = True
            self.all_dirty = False
            self._cursor = None

        model_payload = self.console.model
        model_text = render_model(model_payload) if model_payload is not None \
            else "(no model yet)"
        pending_text = json.dumps(self.console.pending, indent=2)
        console_total, console_state = self.console.console_state()
        body_rows = max(1, top_h - 2)
        visible, _, console_scrollbar = self._console_view(
            console_total, console_state, body_rows
        )
        console_key = (
            console_total,
            console_state,
            self.console_follow,
            self.console_scroll_end,
        )

        if model_text != self._last_model:
            self.model_dirty = True
        if pending_text != self._last_pending:
            self.settings_dirty = True
        if console_key != self._last_console:
            self.console_dirty = True
        cmd_state = (self.input_buf, self.status)
        if cmd_state != self._last_cmd:
            self.command_dirty = True

        updated = False
        try:
            if self.model_dirty:
                model = curses.newwin(top_h, model_w, 0, 0)
                self._draw_pane(
                    model, "Board", model_text.splitlines(),
                    segments=render_board_segments(model_payload))
                self._last_model = model_text
                self.model_dirty = False
                updated = True
            if self.settings_dirty:
                settings = curses.newwin(top_h, settings_w, 0, model_w)
                self._draw_pane(
                    settings, "Settings", pending_text.splitlines())
                self._last_pending = pending_text
                self.settings_dirty = False
                updated = True
            if self.console_dirty:
                console = curses.newwin(
                    top_h, console_w, 0, model_w + settings_w)
                self._draw_pane(
                    console, "Console",
                    [text for text, _ in visible],
                    [curses.A_REVERSE if sent else curses.A_NORMAL
                     for _, sent in visible],
                    scrollbar=console_scrollbar,
                )
                self._last_console = console_key
                self.console_dirty = False
                updated = True
            if self.command_dirty:
                bottom = curses.newwin(bottom_h, w, top_h, 0)
                cmd_lines = [f"] {self.input_buf}"]
                if self.status:
                    cmd_lines.append(self.status)
                self._draw_pane(bottom, "Commands", cmd_lines)
                self._last_cmd = cmd_state
                self.command_dirty = False
                updated = True
        except curses.error:
            self.all_dirty = True
            return

        cursor_y = top_h + 1
        cursor_x = 1 + 2 + len(self.input_buf)
        cursor = (cursor_y, cursor_x)
        if cursor != self._cursor or updated:
            if 0 <= cursor_y < h and 0 <= cursor_x < w - 1:
                try:
                    curses.curs_set(1)
                    self.stdscr.move(cursor_y, cursor_x)
                except curses.error:
                    pass
            self._cursor = cursor
            curses.doupdate()

    def _drain_events(self) -> None:
        """Apply pending events from console threads."""
        while True:
            try:
                kind, payload = self.console.events.get_nowait()
            except queue.Empty:
                break
            if kind == "model":
                self.model_dirty = True
                if self.status == "simulator exited; restarting...":
                    self.status = ""
                    self.command_dirty = True
            elif kind == "restarting":
                self.status = "simulator exited; restarting..."
                self.command_dirty = True
                self.model_dirty = True
            elif kind == "error":
                self.status = str(payload)
                self.command_dirty = True
            elif kind == "exit":
                self.status = "donny exited."
                self.running = False
                self.command_dirty = True
            # "log" events need no flag: their text is in the transcript.

    def _handle_key(self, ch: int) -> None:
        """Handle one keypress."""
        if ch in (curses.KEY_ENTER, 10, 13):
            line = self.input_buf.strip()
            self.input_buf = ""
            self.command_dirty = True
            if not line:
                return
            keep_running = self.console.handle_command(line)
            message = self.console.last_message
            if message is not None:
                self.status = message
            elif keep_running:
                self.status = ""
            self.running = self.running and keep_running
            self.settings_dirty = True
            self.command_dirty = True
            return
        if ch in (curses.KEY_BACKSPACE, 127, 8):
            if self.input_buf:
                self.input_buf = self.input_buf[:-1]
                self.command_dirty = True
            return
        if ch in (4,):  # Ctrl-D
            self.running = False
            return
        if ch == ord("\t"):
            buf = self.input_buf
            text = buf.rsplit(" ", 1)[-1]
            begidx = len(buf) - len(text)
            options = self.console.completion_options(buf, begidx)
            matches = [o for o in options if o.startswith(text)]
            if len(matches) == 1:
                self.input_buf = buf[:begidx] + matches[0] + " "
                self.status = ""
            elif matches:
                common = matches[0]
                for m in matches[1:]:
                    i = 0
                    while i < len(common) and i < len(m) and common[i] == m[i]:
                        i += 1
                    common = common[:i]
                if len(common) > len(text):
                    self.input_buf = buf[:begidx] + common
                    self.status = ""
                else:
                    self.status = " ".join(matches)
            else:
                hint = self.console.completion_hint(buf, begidx)
                if hint is not None:
                    self.status = hint
            self.command_dirty = True
            return
        if ch == curses.KEY_RESIZE:
            self.all_dirty = True
            return
        if ch == curses.KEY_PPAGE:
            self._scroll_console(-self._console_body_rows())
            return
        if ch == curses.KEY_NPAGE:
            self._scroll_console(self._console_body_rows())
            return
        if ch == curses.KEY_END:
            self.console_follow = True
            self.console_scroll_end = None
            self.console_dirty = True
            return
        if ch == curses.KEY_MOUSE:
            try:
                mouse = curses.getmouse()
            except curses.error:
                return
            bstate = mouse[4]
            up = getattr(curses, "BUTTON4_PRESSED", 0)
            down = getattr(curses, "BUTTON5_PRESSED", 0)
            if up and bstate & up:
                self._scroll_console(-3)
            elif down and bstate & down:
                self._scroll_console(3)
            return
        if 0 <= ch <= 255:
            c = chr(ch)
            if c.isprintable():
                self.input_buf += c
                self.command_dirty = True

    def run(self) -> int:
        """Run the TUI event loop."""
        curses.curs_set(1)
        try:
            curses.mousemask(curses.ALL_MOUSE_EVENTS)
        except curses.error:
            pass
        self.stdscr.nodelay(True)
        self.stdscr.timeout(100)
        while self.running and not self.console.stop_event.is_set():
            self._drain_events()
            self._draw()
            try:
                ch = self.stdscr.getch()
            except curses.error:
                ch = -1
            if ch != -1:
                self._handle_key(ch)
        self._drain_events()
        self._draw(force=True)
        self.stdscr.nodelay(False)
        self.stdscr.timeout(-1)
        return 0


def run_tui(
    stdscr,
    elf: Path,
    image: Path,
    log_stream: TextIO | None = None,
    host_mode: bool = False,
) -> int:
    """Start console and run curses TUI."""
    console = DonnyConsole(
        elf, image, log_stream=log_stream, host_mode=host_mode
    )
    console.quiet = True
    console.auto_restart = True
    try:
        console.start()
        tui = DonnyTUI(stdscr, console)
        return tui.run()
    finally:
        console.close()


def main(argv: list[str] | None = None) -> int:
    """Program entry point."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--elf",
        type=Path,
        default=DONNY_ELF,
        help="Path to donny.elf inside the dev container "
             "(default: %(default)s); host mode always runs "
             "donny_hwsim.elf",
    )
    parser.add_argument(
        "--new-nvs",
        action="store_true",
        help="Erase the NVS partition before starting donny",
    )
    args = parser.parse_args(argv)

    host_mode = not in_container()
    if host_mode and is_wsl(platform.release(), os.environ):
        die(
            "host mode needs a real-Linux Docker host (Linux Mint): "
            "under WSL/Docker Desktop the container runs in a cloned "
            "network namespace, so it cannot see the mac80211_hwsim "
            "radios and port 8080 would be unreachable. Run inside "
            "the dev container (stub donny) or on Mint instead."
        )
    if host_mode and args.elf != DONNY_ELF:
        die(
            "--elf is only supported inside the dev container; "
            "host mode always runs donny_hwsim.elf"
        )

    elf = DONNY_HWSIM_ELF if host_mode else args.elf
    if not elf.is_absolute():
        elf = (Path.cwd() / elf).resolve()
    if not elf.is_file():
        if host_mode:
            die(
                f"donny_hwsim executable not found: {elf}\n"
                "Build it with:\n"
                "  ./scripts/dev.py build "
                "components/simulator/exe/donny_hwsim"
            )
        die(
            f"donny executable not found: {elf}\n"
            "Build it with:\n"
            "  ./scripts/dev.py build components/simulator/exe/donny"
        )

    image = (
        elf.parent / HWSIM_FLASH_FILE_NAME
        if host_mode
        else flash_image_path(elf)
    )
    if args.new_nvs:
        try:
            erased = erase_nvs_partitions(image)
        except (OSError, ValueError) as error:
            die(f"cannot erase the NVS in {image}: {error}")
        if not erased:
            print(
                f"donny.py: no flash image yet at {image}",
                file=sys.stderr,
            )

    try:
        _log_path, log_stream = open_session_log(LOG_DIR)
    except OSError as error:
        die(f"cannot create log file in {LOG_DIR}: {error}")

    try:
        return curses.wrapper(
            lambda stdscr: run_tui(
                stdscr, elf, image, log_stream, host_mode
            )
        )
    finally:
        if not log_stream.closed:
            log_stream.close()


if __name__ == "__main__":
    raise SystemExit(main())
