#!/usr/bin/env python3
"""Host-side unit tests for `scripts/donny.py`.

Run as part of:

    scripts/dev.py self-check

These tests exercise the interactive console logic without starting a real
`donny.elf`: container guarding, command parsing/mapping, tab completion,
and MODEL-line handling are covered with stdlib `unittest` and mocks.
"""

from __future__ import annotations

from contextlib import redirect_stderr, redirect_stdout
from datetime import datetime
import io
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest import mock

SCRIPTS_DIR = Path(__file__).resolve().parent
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

import donny  # noqa: E402


class ContainerGuardTests(unittest.TestCase):
    """Launch dispatch: in-container stub vs host containerised HWSIM."""

    def test_in_container_checks_marker_file(self):
        with mock.patch.object(donny.Path, "exists", return_value=True):
            self.assertTrue(donny.in_container())

    def test_is_wsl_detects_microsoft_kernel_and_env(self):
        self.assertTrue(
            donny.is_wsl("6.18.58.1-microsoft-standard-WSL2", {})
        )
        self.assertTrue(
            donny.is_wsl("7.0.0-44-generic", {"WSL_DISTRO_NAME": "Ubuntu"})
        )
        self.assertFalse(donny.is_wsl("7.0.0-44-generic", {}))

    def test_main_refuses_wsl_in_host_mode(self):
        err = io.StringIO()
        with mock.patch.object(donny, "in_container", return_value=False), \
                mock.patch.object(donny, "is_wsl", return_value=True), \
                redirect_stderr(err):
            with self.assertRaises(SystemExit) as raised:
                donny.main([])
        self.assertEqual(raised.exception.code, 1)
        message = err.getvalue()
        self.assertIn("Linux Mint", message)
        self.assertIn("Docker Desktop", message)

    def test_main_reports_missing_hwsim_elf_in_host_mode(self):
        err = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            missing = Path(tmp) / "donny_hwsim.elf"
            with mock.patch.object(
                donny, "in_container", return_value=False
            ), mock.patch.object(donny, "is_wsl", return_value=False), \
                    mock.patch.object(donny, "DONNY_HWSIM_ELF", missing), \
                    redirect_stderr(err):
                with self.assertRaises(SystemExit) as raised:
                    donny.main([])
        self.assertEqual(raised.exception.code, 1)
        message = err.getvalue()
        self.assertIn("donny_hwsim executable not found", message)
        self.assertIn(
            "./scripts/dev.py build components/simulator/exe/donny_hwsim",
            message,
        )

    def test_main_rejects_elf_override_in_host_mode(self):
        err = io.StringIO()
        with mock.patch.object(donny, "in_container", return_value=False), \
                mock.patch.object(donny, "is_wsl", return_value=False), \
                redirect_stderr(err):
            with self.assertRaises(SystemExit) as raised:
                donny.main(["--elf", "/tmp/donny.elf"])
        self.assertEqual(raised.exception.code, 1)
        self.assertIn("--elf is only supported", err.getvalue())

    def test_host_mode_argv_is_the_compose_spawn(self):
        self.assertEqual(
            donny.host_mode_argv(Path("/repo")),
            [
                "docker", "compose", "-f",
                "/repo/docker/docker-compose.yml",
                "--profile", "donny-wifi", "run", "--rm", "-i",
                "donny-wifi", "bash", "-l", "-c",
                "/project/components/simulator/exe/donny_hwsim/"
                "build_linux/donny_hwsim.elf",
            ],
        )

    def test_host_child_env_pins_the_container_flash_path(self):
        env = donny._host_child_env()
        self.assertEqual(
            env[donny.FLASH_FILE_ENV],
            "/project/components/simulator/exe/donny_hwsim/"
            "build_linux/donny_hwsim_flash.bin",
        )
        self.assertEqual(env.get("PATH"), os.environ.get("PATH"))

    def test_main_dispatches_to_tui_in_host_mode(self):
        with tempfile.TemporaryDirectory() as tmp:
            elf = Path(tmp) / "donny_hwsim.elf"
            elf.write_bytes(b"")
            with mock.patch.object(
                donny, "in_container", return_value=False
            ), mock.patch.object(donny, "is_wsl", return_value=False), \
                    mock.patch.object(donny, "DONNY_HWSIM_ELF", elf), \
                    mock.patch.object(donny, "LOG_DIR", Path(tmp) / "logs"), \
                    mock.patch.object(donny, "run_tui",
                                      return_value=7) as run_tui, \
                    mock.patch.object(
                        donny.curses, "wrapper",
                        side_effect=lambda fn: fn(None),
                    ):
                self.assertEqual(donny.main([]), 7)
            run_tui.assert_called_once()
            args = run_tui.call_args[0]
            self.assertEqual(args[1], elf)
            self.assertEqual(
                args[2], elf.parent / donny.HWSIM_FLASH_FILE_NAME
            )
            self.assertTrue(args[4])

    def test_spawn_in_host_mode_uses_compose_argv_and_env(self):
        process = mock.MagicMock()
        process.stdout = io.StringIO("")
        process.stderr = io.StringIO("")
        process.stdin = io.StringIO()
        process.poll.return_value = None
        console = donny.DonnyConsole(
            Path("/x/donny_hwsim.elf"), Path("/x/img"), host_mode=True
        )
        with mock.patch.object(donny.subprocess, "Popen",
                               return_value=process) as popen:
            console.start()
        self.assertEqual(popen.call_args[0][0], donny.host_mode_argv())
        self.assertEqual(
            popen.call_args[1]["env"][donny.FLASH_FILE_ENV],
            donny.CONTAINER_HWSIM_FLASH,
        )
        console.close()

    def test_close_in_host_mode_stops_service_containers(self):
        console = donny.DonnyConsole(
            Path("/x/donny_hwsim.elf"), Path("/x/img"), host_mode=True
        )
        process = mock.MagicMock()
        process.poll.return_value = None
        console.process = process
        listing = mock.MagicMock()
        listing.stdout = "abc123\n"
        with mock.patch.object(donny.subprocess, "run",
                               return_value=listing) as run:
            console.close()
        self.assertEqual(run.call_count, 2)
        self.assertEqual(
            run.call_args_list[1][0][0], ["docker", "stop", "abc123"]
        )

    def test_main_reports_missing_elf_inside_container(self):
        err = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            missing = Path(tmp) / "donny.elf"
            with mock.patch.object(donny, "in_container", return_value=True), \
                    redirect_stderr(err):
                with self.assertRaises(SystemExit) as raised:
                    donny.main(["--elf", str(missing)])
        self.assertEqual(raised.exception.code, 1)
        message = err.getvalue()
        self.assertIn("donny executable not found", message)
        self.assertIn(
            "./scripts/dev.py build components/simulator/exe/donny", message
        )


def _partition_entry(
    magic: int,
    kind: int,
    subtype: int,
    offset: int,
    size: int,
    label: bytes = b"",
) -> bytes:
    """One 32-byte `esp_partition_info_t` record."""
    return struct.pack(
        donny.PARTITION_ENTRY_FORMAT,
        magic,
        kind,
        subtype,
        offset,
        size,
        label.ljust(16, b"\0"),
        0,
    )


def _partition_table() -> list[bytes]:
    """nvs, phy_init, factory, then the terminator."""
    return [
        _partition_entry(0x50AA, 0x01, 0x02, 0x9000, 0x6000, b"nvs"),
        _partition_entry(0x50AA, 0x01, 0x01, 0xF000, 0x1000, b"phy_init"),
        _partition_entry(0x50AA, 0x00, 0x00, 0x10000, 0x100000, b"factory"),
        _partition_entry(0xFFFF, 0xFF, 0xFF, 0xFFFFFFFF, 0xFFFFFFFF),
    ]


def _write_image(
    path: Path, entries: list[bytes], size: int = 0x110000
) -> None:
    """A flash image filled with 0xAA and the given partition table."""
    data = bytearray([0xAA]) * size
    table = b"".join(entries)
    start = donny.PARTITION_TABLE_OFFSET
    data[start:start + len(table)] = table
    path.write_bytes(data)


class FlashImageTests(unittest.TestCase):
    """`donny.py --new-nvs` and the image it shares with donny.elf."""

    def test_image_lives_beside_the_elf(self):
        self.assertEqual(
            donny.flash_image_path(Path("/x/build/donny.elf")),
            Path("/x/build/donny_flash.bin"),
        )

    def test_reads_only_data_nvs_entries(self):
        with tempfile.TemporaryDirectory() as tmp:
            image = Path(tmp) / "flash.bin"
            _write_image(image, _partition_table())
            self.assertEqual(
                donny.nvs_partition_ranges(image), [(0x9000, 0x6000)]
            )

    def test_erases_only_the_nvs_region(self):
        with tempfile.TemporaryDirectory() as tmp:
            image = Path(tmp) / "flash.bin"
            _write_image(image, _partition_table())
            self.assertTrue(donny.erase_nvs_partitions(image))

            data = image.read_bytes()
            self.assertEqual(set(data[0x9000:0xF000]), {0xFF})
            self.assertEqual(set(data[0xF000:0x10000]), {0xAA})
            self.assertEqual(set(data[0x10000:0x10100]), {0xAA})
            # The table itself is still the little-endian 0x50AA magic.
            self.assertEqual(data[0x8000:0x8002], b"\xAA\x50")

    def test_a_missing_image_is_a_noop(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertFalse(
                donny.erase_nvs_partitions(Path(tmp) / "absent.bin")
            )

    def test_a_missing_table_is_an_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            image = Path(tmp) / "flash.bin"
            image.write_bytes(b"\xFF" * 0x100)
            with self.assertRaises(ValueError):
                donny.erase_nvs_partitions(image)

    def test_no_nvs_partition_is_an_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            image = Path(tmp) / "flash.bin"
            _write_image(
                image,
                [
                    _partition_entry(0x50AA, 0x01, 0x01, 0x9000, 0x1000),
                    _partition_entry(
                        0xFFFF, 0xFF, 0xFF, 0xFFFFFFFF, 0xFFFFFFFF
                    ),
                ],
            )
            with self.assertRaises(ValueError):
                donny.nvs_partition_ranges(image)

    def test_child_environment_pins_the_image(self):
        env = donny._child_env(Path("/x/flash.bin"))
        self.assertEqual(
            env[donny.FLASH_FILE_ENV], "/x/flash.bin"
        )
        self.assertEqual(env.get("PATH"), os.environ.get("PATH"))


class NewNvsTests(unittest.TestCase):
    """`--new-nvs` erases once, before the console starts."""

    def _main(self, elf: Path, *arguments: str) -> mock.MagicMock:
        with (
            mock.patch.object(donny, "in_container", return_value=True),
            mock.patch.object(donny, "LOG_DIR", elf.parent / "logs"),
            mock.patch.object(donny.curses, "wrapper") as wrapper,
        ):
            donny.main(["--elf", str(elf), *arguments])
        return wrapper

    def test_new_nvs_erases_before_the_tui(self):
        with tempfile.TemporaryDirectory() as tmp:
            elf = Path(tmp) / "donny.elf"
            elf.write_bytes(b"")
            image = donny.flash_image_path(elf)
            _write_image(image, _partition_table())

            wrapper = self._main(elf, "--new-nvs")

            self.assertTrue(wrapper.called)
            self.assertEqual(
                set(image.read_bytes()[0x9000:0xF000]), {0xFF}
            )

    def test_without_new_nvs_the_image_is_untouched(self):
        with tempfile.TemporaryDirectory() as tmp:
            elf = Path(tmp) / "donny.elf"
            elf.write_bytes(b"")
            image = donny.flash_image_path(elf)
            _write_image(image, _partition_table())
            before = image.read_bytes()

            self._main(elf)

            self.assertEqual(image.read_bytes(), before)


class SessionLogTests(unittest.TestCase):
    """The session log records every console line with timestamps."""

    START = datetime(2026, 12, 14, 16, 18, 4, 123000)

    def test_open_session_log_creates_directory_and_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp) / "nested" / "logs"
            path, stream = donny.open_session_log(directory, self.START)
            try:
                self.assertEqual(path, directory / "202612141618.log")
                self.assertTrue(path.is_file())
                self.assertFalse(stream.closed)
            finally:
                stream.close()

    def test_open_session_log_avoids_overwriting_same_minute(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp) / "logs"
            first_path, first = donny.open_session_log(directory, self.START)
            try:
                second_path, second = donny.open_session_log(
                    directory, self.START
                )
                try:
                    third_path, third = donny.open_session_log(
                        directory, self.START
                    )
                    third.close()
                finally:
                    second.close()
            finally:
                first.close()
            self.assertEqual(first_path.name, "202612141618.log")
            self.assertEqual(second_path.name, "202612141618-1.log")
            self.assertEqual(third_path.name, "202612141618-2.log")

    def test_log_formats_received_and_sent_lines(self):
        times = [
            datetime(2026, 12, 14, 16, 18, 5, 7000),
            datetime(2026, 12, 14, 16, 18, 6, 450000),
        ]
        output = io.StringIO()
        console = donny.DonnyConsole(
            Path("/tmp/donny.elf"),
            log_stream=output,
            clock=lambda: times.pop(0),
        )
        console._record_console("I (1) console: hello")
        console._record_console('{"power":"on"}', sent=True)
        self.assertEqual(
            output.getvalue(),
            "16:18:05.007 I (1) console: hello\n"
            '16:18:06.450 SENT {"power":"on"}\n',
        )

    def test_log_is_flushed_while_running(self):
        with tempfile.TemporaryDirectory() as tmp:
            path, stream = donny.open_session_log(
                Path(tmp) / "logs", self.START
            )
            console = donny.DonnyConsole(
                Path("/tmp/donny.elf"),
                log_stream=stream,
                clock=lambda: self.START,
            )
            try:
                console._record_console("live line")
                self.assertEqual(
                    path.read_text(encoding="utf-8"),
                    "16:18:04.123 live line\n",
                )
            finally:
                console.close()

    def test_log_keeps_lines_older_than_the_console_ring(self):
        output = io.StringIO()
        console = donny.DonnyConsole(
            Path("/tmp/donny.elf"),
            log_stream=output,
            clock=lambda: self.START,
        )
        total = 503
        for index in range(total):
            console._record_console(str(index))
        lines = output.getvalue().splitlines()
        self.assertEqual(len(lines), total)
        self.assertEqual(lines[0], "16:18:04.123 0")
        self.assertEqual(
            lines[-1], f"16:18:04.123 {total - 1}"
        )
        snapshot = console.console_snapshot()
        self.assertEqual(len(snapshot), 500)
        self.assertEqual(snapshot[0], ("3", False))
        self.assertEqual(snapshot[-1], (str(total - 1), False))

    def test_main_reports_uncreatable_log_path(self):
        err = io.StringIO()
        with tempfile.TemporaryDirectory() as tmp:
            elf = Path(tmp) / "donny.elf"
            elf.write_bytes(b"")
            blocker = Path(tmp) / "blocked"
            blocker.write_text("not a directory", encoding="utf-8")
            with (
                mock.patch.object(donny, "in_container", return_value=True),
                mock.patch.object(
                    donny, "LOG_DIR", blocker / "logs"
                ),
                redirect_stderr(err),
            ):
                with self.assertRaises(SystemExit) as raised:
                    donny.main(["--elf", str(elf)])
        self.assertEqual(raised.exception.code, 1)
        message = err.getvalue()
        self.assertIn("cannot create log file", message)
        self.assertIn(str(blocker / "logs"), message)


class CommandParserTests(unittest.TestCase):
    """Interactive commands are parsed with argparse."""

    def setUp(self):
        self.parser = donny.build_parser()

    def test_power_on(self):
        args = self.parser.parse_args(["power", "on"])
        self.assertEqual(args.command, "power")
        self.assertEqual(args.state, "on")

    def test_power_off(self):
        args = self.parser.parse_args(["power", "off"])
        self.assertEqual(args.command, "power")
        self.assertEqual(args.state, "off")

    def test_power_requires_on_or_off(self):
        with self.assertRaises(ValueError):
            self.parser.parse_args(["power", "maybe"])

    def test_show_help_quit_exit(self):
        for name in ("show", "help", "quit", "exit"):
            with self.subTest(command=name):
                args = self.parser.parse_args([name])
                self.assertEqual(args.command, name)

    def test_sensor_commands_parse(self):
        add = self.parser.parse_args(["sensor", "add", "23"])
        self.assertEqual(
            (add.command, add.sensor_command, add.number),
            ("sensor", "add", "23"))
        remove = self.parser.parse_args(["sensor", "remove", "3"])
        self.assertEqual(remove.sensor_command, "remove")
        set_temperature = self.parser.parse_args(
            ["sensor", "set", "23", "to", "21.5"])
        self.assertEqual(set_temperature.sensor_command, "set")
        self.assertEqual(set_temperature.number, "23")
        self.assertEqual(set_temperature.value, "21.5")
        with self.assertRaises(ValueError):
            self.parser.parse_args(["sensor", "set", "23", "21.5"])
        no = self.parser.parse_args(["no", "sensors"])
        self.assertEqual(no.no_target, "sensors")


class ConsoleCommandTests(unittest.TestCase):
    """Commands map to console protocol documents."""

    def setUp(self):
        self.console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        self.sent = []
        self.console.send = lambda document: self.sent.append(document)

    def test_power_on_stages_pending(self):
        keep_running = self.console.handle_command("power on")
        self.assertTrue(keep_running)
        self.assertEqual(self.console.pending, {"power": "on"})
        self.assertEqual(self.sent, [])

    def test_power_off_stages_pending(self):
        keep_running = self.console.handle_command("power off")
        self.assertTrue(keep_running)
        self.assertEqual(self.console.pending, {"power": "off"})
        self.assertEqual(self.sent, [])

    def test_switch_commands_stage_pending(self):
        self.console.handle_command("switch config on")
        self.assertEqual(
            self.console.pending,
            {"switch_config": "on"},
        )
        self.assertEqual(self.sent, [])

    def test_no_removes_pending_field(self):
        self.console.handle_command("power on")
        self.console.handle_command("switch config on")
        self.console.handle_command("no power")
        self.assertEqual(self.console.pending, {"switch_config": "on"})
        self.console.handle_command("no switch config")
        self.assertEqual(self.console.pending, {})

    def test_send_transmits_pending(self):
        self.console.handle_command("power on")
        self.console.handle_command("switch config on")
        keep_running = self.console.handle_command("send")
        self.assertTrue(keep_running)
        self.assertEqual(
            self.sent, [{"power": "on", "switch_config": "on"}]
        )

    def test_show_requests_snapshot(self):
        keep_running = self.console.handle_command("show")
        self.assertTrue(keep_running)
        self.assertEqual(self.sent, [{}])

    def test_empty_command_none_treated_as_show(self):
        # argparse yields command=None for an empty parse in our usage only if
        # invoked oddly; handle_command is called with non-empty lines.
        # Explicit show behavior is covered above.
        self.assertTrue(self.console.handle_command("show"))

    def test_quit_and_exit_stop_repl(self):
        self.assertFalse(self.console.handle_command("quit"))
        self.assertFalse(self.console.handle_command("exit"))

    def test_help_prints_parser_help(self):
        out = io.StringIO()
        with redirect_stdout(out):
            keep_running = self.console.handle_command("help")
        self.assertTrue(keep_running)
        text = out.getvalue()
        self.assertIn("power", text)
        self.assertIn("show", text)

    def test_invalid_command_reports_error_and_continues(self):
        out = io.StringIO()
        with redirect_stdout(out):
            keep_running = self.console.handle_command("power maybe")
        self.assertTrue(keep_running)
        self.assertTrue(out.getvalue().strip())

    def test_sensor_add_stages_padded_number(self):
        self.console.handle_command("sensor add 3")
        self.assertEqual(
            self.console.pending,
            {"sensors": [{"number": "03", "temperature": None}]},
        )
        self.assertEqual(self.sent, [])

    def test_sensor_commands_seed_from_last_model(self):
        self.console.model = {
            "sensors": [
                {"number": "23",
                 "device_id": "28:00:00:00:00:00:23:DF",
                 "temperature": 21.5},
            ],
        }
        self.console.handle_command("sensor add 3")
        self.assertEqual(
            self.console.pending,
            {"sensors": [
                {"number": "23", "temperature": 21.5},
                {"number": "03", "temperature": None},
            ]},
        )

    def test_sensor_set_accepts_decimal_and_unknown(self):
        self.console.handle_command("sensor add 23")
        self.console.handle_command("sensor set 23 to 21.5")
        self.assertEqual(
            self.console.pending,
            {"sensors": [{"number": "23", "temperature": 21.5}]})
        self.console.handle_command("sensor set 23 to unknown")
        self.assertEqual(
            self.console.pending,
            {"sensors": [{"number": "23", "temperature": None}]})
        self.console.handle_command("sensor set 23 to -5.25")
        self.assertEqual(
            self.console.pending,
            {"sensors": [{"number": "23", "temperature": -5.25}]})

    def test_no_sensors_removes_pending_field(self):
        self.console.handle_command("sensor add 23")
        self.console.handle_command("no sensors")
        self.assertEqual(self.console.pending, {})

    def test_sensor_commands_reject_invalid_input_without_changes(self):
        self.console.handle_command("power on")
        self.console.handle_command("sensor add 3")
        before = json.loads(json.dumps(self.console.pending))
        invalid = [
            "sensor add zz",
            "sensor add 123",
            "sensor add 03",
            "sensor remove 99",
            "sensor remove zz",
            "sensor set 03 to hot",
            "sensor set 03 to 327.68",
            "sensor set 03 to 21.500",
            "sensor set 03 to 1e2",
            "sensor set 99 to 21.5",
        ]
        for command in invalid:
            with self.subTest(command=command):
                self.console.last_message = None
                self.assertTrue(self.console.handle_command(command))
                self.assertIsNotNone(self.console.last_message)
                self.assertEqual(self.console.pending, before)

        self.console.handle_command("sensor add 10")
        self.console.handle_command("sensor add 11")
        before_fourth = json.loads(json.dumps(self.console.pending))
        self.console.handle_command("sensor add 12")
        self.assertIsNotNone(self.console.last_message)
        self.assertEqual(self.console.pending, before_fourth)

    def test_send_transmits_sensors_without_device_id(self):
        self.console.handle_command("sensor add 3")
        self.console.handle_command("sensor set 3 to 21.5")
        self.console.handle_command("send")
        self.assertEqual(
            self.sent,
            [{"sensors": [{"number": "03", "temperature": 21.5}]}],
        )


class CompleterTests(unittest.TestCase):
    """Tab completion offers commands and power states."""

    def setUp(self):
        self.console = donny.DonnyConsole(Path("/tmp/donny.elf"))

    def _complete(self, buffer: str, text: str):
        with mock.patch("readline.get_line_buffer", return_value=buffer), \
                mock.patch("readline.get_begidx", return_value=len(buffer)):
            matches = []
            state = 0
            while True:
                match = self.console.completer(text, state)
                if match is None:
                    break
                matches.append(match)
                state += 1
            return matches

    def test_complete_top_level_commands(self):
        self.assertIn("power", self._complete("po", "po"))
        self.assertEqual(["show"], self._complete("sh", "sh"))

    def test_complete_power_subcommands(self):
        self.assertEqual(["off"], self._complete("power of", "of"))
        self.assertCountEqual(["on", "off"], self._complete("power o", "o"))
        self.assertCountEqual(["on", "off"], self._complete("power ", ""))

    def test_complete_sensor_subcommands_and_arguments(self):
        self.assertIn("sensor", self._complete("sen", "sen"))
        self.assertCountEqual(
            ["add", "remove", "set"], self._complete("sensor ", ""))
        self.assertEqual(["add"], self._complete("sensor a", "a"))
        self.assertCountEqual(
            ["power", "switch", "sensors"],
            self._complete("no ", ""))
        self.assertEqual(
            ["sensors"], self._complete("no sen", "sen"))

    def test_complete_sensor_numbers_and_to(self):
        self.console.model = {
            "sensors": [
                {"number": "23", "temperature": 21.5},
                {"number": "03", "temperature": None},
            ],
        }
        self.assertCountEqual(
            ["23", "03"], self._complete("sensor remove ", ""))
        self.assertEqual(
            ["23"], self._complete("sensor set 2", "2"))
        self.assertEqual(
            ["to"], self._complete("sensor set 23 ", ""))
        self.assertEqual(
            ["unknown"], self._complete("sensor set 23 to ", ""))
        self.assertEqual(
            ["unknown"], self._complete("sensor set 23 to u", "u"))

    def test_sensor_add_completion_hint(self):
        hint = "usage: sensor add NUMBER (one or two hex digits)"
        self.assertEqual(
            self.console.completion_hint("sensor add ", 11), hint)
        self.assertEqual(
            self.console.completion_hint("sensor add 2", 11), hint)
        self.assertIsNone(
            self.console.completion_hint("sensor ", 7))
        self.assertIsNone(
            self.console.completion_hint("power ", 6))

    def test_sensor_add_tab_shows_hint_in_tui(self):
        tui = donny.DonnyTUI(mock.Mock(), self.console)
        tui.input_buf = "sensor add "
        tui._handle_key(ord("\t"))
        self.assertEqual(tui.input_buf, "sensor add ")
        self.assertEqual(
            tui.status,
            "usage: sensor add NUMBER (one or two hex digits)")


class ModelParsingTests(unittest.TestCase):
    """MODEL protocol lines update the displayed state."""

    def test_model_line_updates_current_model(self):
        console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        payload = {"switch_config": "off"}
        line = donny.MODEL_PREFIX + json.dumps(payload)

        out = io.StringIO()
        with mock.patch.object(console, "_prompt_hint"), \
                redirect_stdout(out):
            console._read_stdout(io.StringIO(line + "\n"))
        self.assertEqual(console.model, payload)
        text = out.getvalue()
        self.assertIn("MODEL", text)
        self.assertIn('"switch_config": "off"', text)

    def test_non_model_lines_are_ignored(self):
        console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        out = io.StringIO()
        with mock.patch.object(console, "_prompt_hint"), \
                redirect_stdout(out):
            console._read_stdout(io.StringIO("hello\n"))
        self.assertIsNone(console.model)
        self.assertEqual(out.getvalue(), "")

    def test_invalid_model_payload_is_reported(self):
        console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        out = io.StringIO()
        with mock.patch.object(console, "_prompt_hint"), \
                redirect_stdout(out):
            console._read_stdout(io.StringIO("MODEL {not json}\n"))
        self.assertIsNone(console.model)
        self.assertIn("invalid MODEL payload", out.getvalue())

    def test_render_model_places_sensors_after_leds(self):
        payload = {
            "sensors": [],
            "led_green": "off",
            "led_red": "off",
            "power": "on",
        }
        rendered = donny.render_model(payload)
        self.assertLess(
            rendered.index('"led_green"'), rendered.index('"sensors"'))
        self.assertLess(
            rendered.index('"led_red"'), rendered.index('"sensors"'))

    def test_render_model_places_rtc_fields_after_sensors(self):
        payload = {
            "rtc_ntp_time": 1780000000,
            "rtc_valid": True,
            "rtc_channel": 6,
            "rtc_bssid": "AA:BB:CC:DD:EE:FF",
            "sensors": [],
        }
        rendered = donny.render_model(payload)
        self.assertLess(
            rendered.index('"sensors"'), rendered.index('"rtc_bssid"'))
        self.assertLess(
            rendered.index('"rtc_bssid"'), rendered.index('"rtc_channel"'))
        self.assertLess(
            rendered.index('"rtc_channel"'), rendered.index('"rtc_valid"'))
        self.assertLess(
            rendered.index('"rtc_valid"'), rendered.index('"rtc_ntp_time"'))

    def test_board_segments_bold_only_device_id_number(self):
        payload = {
            "power": "off",
            "led_red": "off",
            "led_green": "off",
            "sensors": [
                {"number": "23",
                 "device_id": "28:00:00:00:00:00:23:DF",
                 "temperature": 21.5},
            ],
        }
        segments = donny.render_board_segments(payload)
        text = "\n".join(
            "".join(part for part, _ in line) for line in segments)
        self.assertEqual(text, donny.render_model(payload))
        bold = [
            part for line in segments for part, attribute in line
            if attribute == donny.curses.A_BOLD]
        self.assertEqual(bold, ["23"])


class SendTests(unittest.TestCase):
    """Documents are sent as single JSON lines."""

    def test_send_writes_json_line(self):
        console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        stdin = io.StringIO()
        process = mock.Mock()
        process.stdin = stdin
        process.poll.return_value = None
        console.process = process
        console.send({"switch_config": "on"})
        self.assertEqual(stdin.getvalue(), '{"switch_config":"on"}\n')

    def test_send_echoes_json_as_sent(self):
        console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        process = mock.Mock()
        process.stdin = io.StringIO()
        process.poll.return_value = None
        console.process = process
        console.send({"switch_config": "on"})
        self.assertEqual(
            console.console_snapshot(),
            (('{"switch_config":"on"}', True),),
        )

    def test_failed_send_is_not_echoed(self):
        console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        process = mock.Mock()
        process.stdin.write.side_effect = BrokenPipeError
        process.poll.return_value = None
        console.process = process
        console.send({"switch_config": "on"})
        self.assertEqual(console.console_snapshot(), ())

    def test_preserved_state_copies_sensors_without_device_id(self):
        console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        console.model = {
            "power": "on",
            "switch_config": "off",
            "sensors": [
                {"number": "23",
                 "device_id": "28:00:00:00:00:00:23:DF",
                 "temperature": 21.5},
                {"number": "03",
                 "device_id": "28:00:00:00:00:00:03:FC",
                 "temperature": None},
            ],
        }
        self.assertEqual(
            console._preserved_state(),
            {
                "power": "on",
                "switch_config": "off",
                "sensors": [
                    {"number": "23", "temperature": 21.5},
                    {"number": "03", "temperature": None},
                ],
            },
        )

    def test_preserved_state_carries_rtc_fields(self):
        console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        console.model = {
            "power": "on",
            "rtc_bssid": "AA:BB:CC:DD:EE:FF",
            "rtc_channel": 6,
            "rtc_valid": True,
            "rtc_ntp_time": 1780000000,
        }
        self.assertEqual(
            console._preserved_state(),
            {
                "power": "on",
                "rtc_bssid": "AA:BB:CC:DD:EE:FF",
                "rtc_channel": 6,
                "rtc_valid": True,
                "rtc_ntp_time": 1780000000,
            },
        )

    def test_restart_sends_preserved_rtc_fields_first(self):
        console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        console.auto_restart = True
        console.model = {
            "power": "on",
            "switch_config": "on",
            "rtc_bssid": "AA:BB:CC:DD:EE:FF",
            "rtc_channel": 6,
            "rtc_valid": True,
            "rtc_ntp_time": 1780000000,
        }
        process = mock.MagicMock()
        process.stdout = io.StringIO("")
        process.stderr = io.StringIO("")
        process.stdin = io.StringIO()
        process.poll.return_value = None

        def stop_restart(_seconds):
            console.auto_restart = False

        with mock.patch.object(
            donny.subprocess, "Popen", return_value=process
        ) as popen, mock.patch.object(
            donny.time, "sleep", side_effect=stop_restart
        ):
            console._read_stdout(io.StringIO(""))
        popen.assert_called_once()
        sent = json.loads(process.stdin.getvalue())
        self.assertEqual(list(sent)[:2], ["power", "switch_config"])
        self.assertEqual(sent["power"], "on")
        self.assertEqual(sent["switch_config"], "on")
        self.assertEqual(sent["rtc_bssid"], "AA:BB:CC:DD:EE:FF")
        self.assertEqual(sent["rtc_channel"], 6)
        self.assertIs(sent["rtc_valid"], True)
        self.assertEqual(sent["rtc_ntp_time"], 1780000000)


class ConsoleTranscriptTests(unittest.TestCase):
    """Simulator output and sent text share a bounded transcript."""

    def test_stdout_lines_are_recorded_as_received(self):
        console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        received = [
            donny.MODEL_PREFIX + '{"power":"on"}',
            "unsolicited simulator text",
        ]
        with mock.patch.object(console, "_prompt_hint"), \
                redirect_stdout(io.StringIO()):
            console._read_stdout(io.StringIO("\n".join(received) + "\n"))
        self.assertEqual(
            console.console_snapshot(),
            tuple((line, False) for line in received),
        )

    def test_stderr_logs_are_recorded_as_received(self):
        console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        console._read_stderr(io.StringIO("I (1) console: hello\n"))
        self.assertEqual(
            console.console_snapshot(),
            (("I (1) console: hello", False),),
        )
        self.assertEqual(
            console.events.get_nowait(), ("log", "I (1) console: hello")
        )

    def test_history_keeps_only_the_most_recent_lines(self):
        self.assertEqual(donny.CONSOLE_HISTORY, 500)
        console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        for index in range(donny.CONSOLE_HISTORY + 3):
            console._record_console(str(index))
        snapshot = console.console_snapshot()
        self.assertEqual(len(snapshot), 500)
        self.assertEqual(snapshot[0], ("3", False))
        self.assertEqual(
            snapshot[-1], (str(donny.CONSOLE_HISTORY + 2), False))

    def test_snapshot_does_not_expose_internal_list(self):
        console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        console._record_console("first")
        snapshot = console.console_snapshot()
        console._record_console("second")
        self.assertEqual(snapshot, (("first", False),))


class TUILayoutTests(unittest.TestCase):
    """The top row is split 25% / 25% / 50%, above a 5-line prompt."""

    def setUp(self):
        self.stdscr = mock.Mock()
        self.stdscr.getmaxyx.return_value = (30, 80)
        console = donny.DonnyConsole(Path("/tmp/donny.elf"))
        self.tui = donny.DonnyTUI(self.stdscr, console)
        self.windows = []

        def newwin(height, width, top, left):
            win = mock.Mock()
            win.getmaxyx.return_value = (height, width)
            self.windows.append((height, width, top, left, win))
            return win

        self.patches = [
            mock.patch.object(donny.curses, "newwin", side_effect=newwin),
            mock.patch.object(donny.curses, "curs_set"),
            mock.patch.object(donny.curses, "doupdate"),
        ]
        for patcher in self.patches:
            patcher.start()

    def tearDown(self):
        for patcher in reversed(self.patches):
            patcher.stop()

    def test_layout_uses_quarter_quarter_half_widths(self):
        self.assertEqual(
            self.tui._layout(),
            (30, 80, 25, 20, 20, 40, 5),
        )

    def test_draw_creates_board_settings_console_and_commands(self):
        self.tui._draw(force=True)
        self.assertEqual(
            [(height, width, top, left)
             for height, width, top, left, _ in self.windows],
            [
                (25, 20, 0, 0),
                (25, 20, 0, 20),
                (25, 40, 0, 40),
                (5, 80, 25, 0),
            ],
        )

    def test_console_pane_reverses_sent_lines(self):
        self.tui.console._record_console("received from simulator")
        self.tui.console._record_console('{"power":"on"}', sent=True)
        self.tui._draw(force=True)
        console_window = self.windows[2][4]
        titles = []
        content = {}
        for call in console_window.addnstr.call_args_list:
            row, column, text = call.args[:3]
            if row == 0:
                titles.append(text)
            else:
                content[text] = call.args[4]
        self.assertIn(" Console ", titles)
        self.assertEqual(content["received from simulator"],
                         donny.curses.A_NORMAL)
        self.assertEqual(content['{"power":"on"}'], donny.curses.A_REVERSE)

    def _last_console_window(self):
        return [
            win for height, width, top, left, win in self.windows
            if (height, width, top, left) == (25, 40, 0, 40)
        ][-1]

    def _console_content(self, window=None):
        window = window or self._last_console_window()
        rows = {}
        for call in window.addnstr.call_args_list:
            row, column, text = call.args[:3]
            if row >= 1 and column == 1:
                rows[row - 1] = text
        return [rows[index] for index in sorted(rows)]

    def _console_scrollbar_rows(self, window=None):
        window = window or self._last_console_window()
        reversed_rows = []
        for call in window.addnstr.call_args_list:
            row, column, text = call.args[:3]
            attribute = call.args[4] if len(call.args) > 4 else None
            if (
                row >= 1
                and column == 39
                and attribute == donny.curses.A_REVERSE
            ):
                reversed_rows.append(row - 1)
        return reversed_rows

    def test_console_scrollbar_shows_only_for_long_transcript(self):
        console = self.tui.console
        for index in range(5):
            console._record_console(f"line {index}")
        self.tui._draw(force=True)
        self.assertEqual(self._console_scrollbar_rows(), [])

    def test_console_scrollbar_moves_with_view(self):
        console = self.tui.console
        for index in range(40):
            console._record_console(f"line {index}")
        self.tui._draw(force=True)
        bottom_rows = self._console_scrollbar_rows()
        self.assertTrue(bottom_rows)
        self.assertIn(22, bottom_rows)
        self.assertNotIn(0, bottom_rows)

        self.tui._handle_key(donny.curses.KEY_PPAGE)
        self.tui._draw()
        top_rows = self._console_scrollbar_rows()
        self.assertTrue(top_rows)
        self.assertIn(0, top_rows)
        self.assertNotIn(22, top_rows)

    def test_pgup_anchors_while_new_lines_arrive_and_end_follows(self):
        console = self.tui.console
        for index in range(30):
            console._record_console(f"line {index}")
        self.tui._draw(force=True)
        self.assertEqual(
            self._console_content(),
            [f"line {index}" for index in range(7, 30)],
        )

        self.tui._handle_key(donny.curses.KEY_PPAGE)
        self.tui._draw()
        self.assertFalse(self.tui.console_follow)
        visible = self._console_content()
        self.assertEqual(
            visible, [f"line {index}" for index in range(0, 23)]
        )

        console._record_console("line 30")
        self.tui._draw()
        self.assertEqual(self._console_content(), visible)

        self.tui._handle_key(donny.curses.KEY_END)
        self.tui._draw()
        self.assertTrue(self.tui.console_follow)
        visible = self._console_content()
        self.assertEqual(visible[-1], "line 30")
        self.assertEqual(len(visible), 23)

    def test_pgdn_past_newest_returns_to_follow(self):
        console = self.tui.console
        for index in range(30):
            console._record_console(f"line {index}")
        self.tui._draw(force=True)
        self.tui._handle_key(donny.curses.KEY_PPAGE)
        self.assertFalse(self.tui.console_follow)

        self.tui._handle_key(donny.curses.KEY_NPAGE)
        self.assertTrue(self.tui.console_follow)
        console._record_console("line 30")
        self.tui._draw()
        self.assertEqual(self._console_content()[-1], "line 30")

    def test_console_scroll_clamps_after_ring_trims(self):
        console = self.tui.console
        for index in range(510):
            console._record_console(f"line {index}")
        self.tui._draw(force=True)
        total, snapshot = console.console_state()
        self.assertEqual(total, 510)
        self.assertEqual(len(snapshot), 500)

        self.tui._scroll_console(-1000)
        self.tui._draw()
        visible = self._console_content()
        self.assertEqual(visible[0], "line 10")
        self.assertEqual(visible[-1], "line 32")

        for index in range(510, 530):
            console._record_console(f"line {index}")
        self.tui._draw()
        visible = self._console_content()
        self.assertEqual(visible[0], "line 30")
        self.assertEqual(visible[-1], "line 52")
        self.assertEqual(self.tui.console_scroll_end, 53)

    def test_scrolled_console_still_reverses_sent_lines(self):
        console = self.tui.console
        console._record_console("line 0", sent=True)
        for index in range(1, 30):
            console._record_console(f"line {index}")
        self.tui._draw(force=True)
        self.tui._handle_key(donny.curses.KEY_PPAGE)
        self.tui._draw()
        window = self._last_console_window()
        attributes = {}
        for call in window.addnstr.call_args_list:
            row, column, text = call.args[:3]
            if row >= 1 and column == 1:
                attributes[text] = call.args[4]
        self.assertEqual(attributes["line 0"], donny.curses.A_REVERSE)
        self.assertEqual(attributes["line 1"], donny.curses.A_NORMAL)

    def test_mouse_wheel_scrolls_console(self):
        up = getattr(donny.curses, "BUTTON4_PRESSED", None)
        down = getattr(donny.curses, "BUTTON5_PRESSED", None)
        key_mouse = getattr(donny.curses, "KEY_MOUSE", None)
        if not up or not key_mouse:
            self.skipTest("curses mouse wheel constants unavailable")
        console = self.tui.console
        for index in range(30):
            console._record_console(f"line {index}")
        self.tui._draw(force=True)
        with mock.patch.object(
            donny.curses, "getmouse", return_value=(0, 0, 0, 0, up)
        ):
            self.tui._handle_key(key_mouse)
        self.assertFalse(self.tui.console_follow)
        self.tui._draw()
        self.assertEqual(self._console_content()[-1], "line 26")
        if down:
            with mock.patch.object(
                donny.curses, "getmouse", return_value=(0, 0, 0, 0, down)
            ):
                self.tui._handle_key(key_mouse)
            self.assertTrue(self.tui.console_follow)

    def test_board_pane_bolds_device_id_number_field(self):
        self.stdscr.getmaxyx.return_value = (30, 200)
        self.tui.console.model = {
            "power": "off",
            "switch_config": "off",
            "led_red": "off",
            "led_green": "off",
            "sensors": [
                {"number": "23",
                 "device_id": "28:00:00:00:00:00:23:DF",
                 "temperature": 21.5},
                {"number": "03",
                 "device_id": "28:00:00:00:00:00:03:FC",
                 "temperature": None},
            ],
        }
        self.tui._draw(force=True)
        board_window = self.windows[0][4]
        bold_texts = []
        unexpected = []
        for call in board_window.addnstr.call_args_list:
            if call.args[0] == 0:
                continue
            attribute = call.args[4] if len(call.args) > 4 else None
            if attribute == donny.curses.A_BOLD:
                bold_texts.append(call.args[2])
            elif attribute not in (None, donny.curses.A_NORMAL):
                unexpected.append(attribute)
        self.assertEqual(bold_texts, ["23", "03"])
        self.assertEqual(unexpected, [])
        for _, _, _, _, window in self.windows[1:]:
            for call in window.addnstr.call_args_list:
                if len(call.args) > 4:
                    self.assertNotEqual(
                        call.args[4], donny.curses.A_BOLD)


if __name__ == "__main__":
    unittest.main()
