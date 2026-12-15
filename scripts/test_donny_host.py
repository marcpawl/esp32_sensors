#!/usr/bin/env python3
"""Host-side driver for the donny configuration web page.

Acts as the browser in the Bucket 6 end-to-end verification: fetches
the page at http://localhost:8080, starts the connectivity test with
the fixed simulator station credentials (STASSID / STAPASSWORD, see
hal_hwsim/esp_wifi_hwsim.hpp), polls the result snapshot until the
run finishes, and reports each stage. With --save it also posts the
full form back, waits out the reboot, and re-tests with the saved
values, which is the restart-on-boot check.

The real Sheets destination URL is runtime-only: pass it with
--dest-url or the DONNY_TEST_DEST_URL environment variable. It is
never printed (only a masked form is shown) and neither is the
station password.

Exit codes: 0 = all stages success (or, with --expect-failure, the
test correctly did not succeed), 1 = test failure or timeout,
2 = driver error (page unreachable, bad response, busy test).

Usage:
    python3 scripts/test_donny_host.py \
        --dest-url https://script.google.com/macros/s/<id>/exec

    python3 scripts/test_donny_host.py --wrong-password \
        --expect-failure

    DONNY_TEST_DEST_URL=... python3 scripts/test_donny_host.py --save
"""

from __future__ import annotations

import argparse
import html
import json
import os
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

DEFAULT_BASE_URL = "http://localhost:8080"
DEFAULT_STA_SSID = "STASSID"
DEFAULT_STA_PASSWORD = "STAPASSWORD"
WRONG_STA_PASSWORD = "wrongpass1"
DEFAULT_NTP_HOST = "time.nrc.ca"
DESTINATION_ENV = "DONNY_TEST_DEST_URL"
PLACEHOLDER_DESTINATION = (
    "https://script.google.com/macros/s/DEPLOYMENT_ID/exec"
)
TEST_FIELDS = ("sta_ssid", "sta_password", "ntp_host", "dest_url")

EXIT_OK = 0
EXIT_TEST_FAILED = 1
EXIT_DRIVER_ERROR = 2


class DriverError(Exception):
    """Page-level failure carrying the HTTP status when there is one."""

    def __init__(self, message: str, status: int | None = None) -> None:
        super().__init__(message)
        self.status = status


def _fetch(url: str, timeout: float = 10.0) -> tuple[int, bytes]:
    """GET a URL, returning (status, body); errors become DriverError."""
    try:
        with urllib.request.urlopen(url, timeout=timeout) as response:
            return response.status, response.read()
    except urllib.error.HTTPError as error:
        raise DriverError(
            f"GET {url} returned HTTP {error.code}", error.code
        ) from error
    except (OSError, ValueError) as error:
        raise DriverError(f"GET {url} failed: {error}") from error


def _post(
    url: str, fields: dict[str, str], timeout: float = 30.0
) -> tuple[int, bytes]:
    """POST urlencoded fields, returning (status, body)."""
    data = urllib.parse.urlencode(fields).encode("utf-8")
    request = urllib.request.Request(url, data=data, method="POST")
    try:
        with urllib.request.urlopen(request, timeout=timeout) as response:
            return response.status, response.read()
    except urllib.error.HTTPError as error:
        raise DriverError(
            f"POST {url} returned HTTP {error.code}", error.code
        ) from error
    except (OSError, ValueError) as error:
        raise DriverError(f"POST {url} failed: {error}") from error


_INPUT_TAG = re.compile(r"<input\b[^>]*>")
_ATTRIBUTE = re.compile(r'\b(\w[\w-]*)="([^"]*)"')
_SELECT = re.compile(
    r"<select\b[^>]*>(.*?)</select>", re.IGNORECASE | re.DOTALL
)
_OPTION = re.compile(r"<option\b([^>]*)>", re.IGNORECASE)


def parse_form_fields(page: str) -> dict[str, str]:
    """Extract every named input/select value from the config page."""
    fields: dict[str, str] = {}
    for tag in _INPUT_TAG.findall(page):
        attributes = dict(_ATTRIBUTE.findall(tag))
        name = attributes.get("name")
        if name:
            fields[name] = html.unescape(attributes.get("value", ""))
    for select in _SELECT.finditer(page):
        open_tag = page[select.start():select.start(1)]
        attributes = dict(_ATTRIBUTE.findall(open_tag))
        name = attributes.get("name")
        if not name:
            continue
        options = []
        for option_tag in _OPTION.findall(select.group(1)):
            option = dict(_ATTRIBUTE.findall(option_tag))
            if "value" in option:
                options.append(
                    (html.unescape(option["value"]), option_tag)
                )
        if not options:
            continue
        chosen = next(
            (value for value, attrs in options if "selected" in attrs),
            options[0][0],
        )
        fields[name] = chosen
    return fields


def fetch_page_fields(base_url: str) -> dict[str, str]:
    """GET / and parse its form fields, confirming it is the page."""
    status, body = _fetch(base_url.rstrip("/") + "/")
    if status != 200:
        raise DriverError(f"GET / returned HTTP {status}", status)
    fields = parse_form_fields(body.decode("utf-8", errors="replace"))
    if "sta_ssid" not in fields:
        raise DriverError("response is not the configuration page")
    return fields


def get_snapshot(base_url: str) -> dict:
    """GET /test and parse the operational JSON snapshot."""
    status, body = _fetch(base_url.rstrip("/") + "/test")
    if status != 200:
        raise DriverError(f"GET /test returned HTTP {status}", status)
    try:
        snapshot = json.loads(body.decode("utf-8", errors="replace"))
    except json.JSONDecodeError as error:
        raise DriverError(f"GET /test returned invalid JSON: {error}") \
            from error
    for key in ("run", "running", "station", "ntp", "destination"):
        if key not in snapshot:
            raise DriverError(f"snapshot is missing {key!r}")
    return snapshot


def format_snapshot(snapshot: dict) -> str:
    """One-line stage summary. Carries no URL or password material."""
    station = snapshot["station"]
    ntp = snapshot["ntp"]
    destination = snapshot["destination"]
    return (
        f"run {snapshot['run']} running={snapshot['running']} "
        f"station={station['state']} ip={station['ip'] or '-'} "
        f"rssi={station['rssi']} "
        f"reason={station['reason']} ({station['reason_text']}) "
        f"ntp={ntp['state']} epoch={ntp['epoch']} "
        f"destination={destination['state']} "
        f"failure={destination['failure']} "
        f"http={destination['http_status']}"
    )


def all_stages_succeeded(snapshot: dict) -> bool:
    """True when a finished run passed every stage."""
    return (
        not snapshot["running"]
        and snapshot["station"]["state"] == "success"
        and snapshot["ntp"]["state"] == "success"
        and snapshot["destination"]["state"] == "success"
    )


def mask_destination(url: str) -> str:
    """Show scheme and host only; the deployment ID stays secret."""
    if not url:
        return "(empty)"
    parsed = urllib.parse.urlsplit(url)
    if parsed.scheme and parsed.netloc:
        return f"{parsed.scheme}://{parsed.netloc}/.../exec"
    return "(unparseable)"


def run_test(
    base_url: str,
    fields: dict[str, str],
    timeout: float,
    expect_failure: bool,
) -> int:
    """POST /test and poll to completion; return an exit code."""
    deadline = time.monotonic() + timeout
    while True:
        try:
            status, _ = _post(base_url.rstrip("/") + "/test", fields)
            break
        except DriverError as error:
            if error.status == 409 and time.monotonic() < deadline:
                time.sleep(1.0)
                continue
            raise
    if status != 202:
        raise DriverError(f"POST /test returned HTTP {status}", status)
    print("test started; polling for completion")
    last_printed = None
    snapshot = None
    while True:
        try:
            snapshot = get_snapshot(base_url)
        except DriverError:
            # The page can blip away (reboot after a save) mid-poll;
            # keep trying until the deadline instead of dying on it.
            if time.monotonic() >= deadline:
                raise
            time.sleep(1.0)
            continue
        if not snapshot["running"]:
            break
        printed = format_snapshot(snapshot)
        if printed != last_printed:
            print(printed)
            last_printed = printed
        if time.monotonic() >= deadline:
            print("timed out waiting for the test to finish")
            print(format_snapshot(snapshot))
            return EXIT_OK if expect_failure else EXIT_TEST_FAILED
        time.sleep(1.0)
    print(format_snapshot(snapshot))
    succeeded = all_stages_succeeded(snapshot)
    if expect_failure:
        return EXIT_OK if not succeeded else EXIT_TEST_FAILED
    return EXIT_OK if succeeded else EXIT_TEST_FAILED


def wait_for_page(
    base_url: str, timeout: float, expect_reboot: bool = False
) -> dict[str, str]:
    """Poll GET / until the page answers.

    With expect_reboot, first wait for the page to go away (the saved
    configuration reboots the ELF a moment after the POST returns, so
    an instantly-successful fetch is still the old instance), then
    wait for it to come back.
    """
    deadline = time.monotonic() + timeout
    if expect_reboot:
        while time.monotonic() < deadline:
            try:
                fetch_page_fields(base_url)
            except DriverError:
                break
            time.sleep(0.5)
        else:
            raise DriverError("page never went down after saving")
    while True:
        try:
            return fetch_page_fields(base_url)
        except DriverError:
            if time.monotonic() >= deadline:
                raise
            time.sleep(1.0)


def save_config(
    base_url: str, fields: dict[str, str], timeout: float
) -> dict[str, str]:
    """POST /config with the full form, wait out the reboot, re-read."""
    status, _ = _post(base_url.rstrip("/") + "/config", fields)
    if status != 200:
        raise DriverError(f"POST /config returned HTTP {status}", status)
    print("configuration saved; waiting for the page to return")
    return wait_for_page(base_url, timeout, expect_reboot=True)


def build_parser() -> argparse.ArgumentParser:
    """CLI parser for the page driver."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--base-url",
        default=os.environ.get("DONNY_TEST_BASE_URL", DEFAULT_BASE_URL),
        help="configuration page origin (default: %(default)s)",
    )
    parser.add_argument(
        "--sta-ssid",
        default=None,
        help=f"station SSID to test (default: {DEFAULT_STA_SSID})",
    )
    parser.add_argument(
        "--sta-password",
        default=None,
        help="station password to test (default: fixed simulator one)",
    )
    parser.add_argument(
        "--wrong-password",
        action="store_true",
        help="test with a deliberately wrong station password",
    )
    parser.add_argument(
        "--ntp-host",
        default=None,
        help=f"NTP host to test (default: page value, {DEFAULT_NTP_HOST})",
    )
    parser.add_argument(
        "--dest-url",
        default=None,
        help=f"destination URL (default: ${DESTINATION_ENV} or the "
             "value already on the page)",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=180.0,
        help="seconds to wait for a test run (default: %(default)s)",
    )
    parser.add_argument(
        "--expect-failure",
        action="store_true",
        help="exit 0 when the test does not fully succeed",
    )
    parser.add_argument(
        "--save",
        action="store_true",
        help="save the submitted form, wait for the reboot, re-test",
    )
    return parser


def main(argv: list[str] | None = None) -> int:
    """Drive one connectivity test (and optionally a save + re-test)."""
    args = build_parser().parse_args(argv)
    base_url = args.base_url.rstrip("/")
    try:
        page_fields = wait_for_page(base_url, min(args.timeout, 30.0))
    except DriverError as error:
        print(f"driver error: {error}", file=sys.stderr)
        print(
            "hint: is donny.py running with the board powered into "
            "Configure mode?",
            file=sys.stderr,
        )
        return EXIT_DRIVER_ERROR

    sta_password = args.sta_password
    if args.wrong_password and sta_password is None:
        sta_password = WRONG_STA_PASSWORD
    if sta_password is None:
        sta_password = DEFAULT_STA_PASSWORD
    destination = (
        args.dest_url
        or os.environ.get(DESTINATION_ENV)
        or page_fields.get("dest_url", "")
    )
    test_fields = {
        "sta_ssid": args.sta_ssid or DEFAULT_STA_SSID,
        "sta_password": sta_password,
        "ntp_host": args.ntp_host
        or page_fields.get("ntp_host")
        or DEFAULT_NTP_HOST,
        "dest_url": destination,
    }
    print(f"page: {base_url}/")
    print(
        f"station: ssid={test_fields['sta_ssid']} password=(hidden) "
        f"ntp={test_fields['ntp_host']} "
        f"destination={mask_destination(destination)}"
    )
    if destination == PLACEHOLDER_DESTINATION:
        print(
            "warning: destination is the placeholder; the destination "
            "stage will report not_configured"
        )
    try:
        result = run_test(
            base_url, test_fields, args.timeout, args.expect_failure
        )
        if args.save and result == EXIT_OK and not args.expect_failure:
            saved = dict(page_fields)
            saved.update(test_fields)
            saved_fields = save_config(base_url, saved, args.timeout)
            retest_fields = {
                field: saved_fields.get(field, "")
                for field in TEST_FIELDS
            }
            print(
                "re-testing with the saved configuration: "
                f"destination={mask_destination(retest_fields['dest_url'])}"
            )
            result = run_test(
                base_url, retest_fields, args.timeout, False
            )
    except DriverError as error:
        print(f"driver error: {error}", file=sys.stderr)
        return EXIT_DRIVER_ERROR
    return result


if __name__ == "__main__":
    raise SystemExit(main())
