# Fix intermittent HTTP client host-test failure

## Goal and core decision

**Goal:** Make the intermittent `http client` host-test failure stop
occurring in WSL, Docker, and CI, by identifying and fixing the actual root
cause — whether it is in the test server, the test setup, or `HttpClient`
itself — and prove the fix with a stress loop plus the full quality gates.

**Core decision:** This work exists to decide exactly where the flake lives
and fix it there, without assuming the harness or the production code is to
blame up front.

## Context

The failure appears in `components/espidfcpp/tests/libespidfcpptestcases/src/`
`test_http_client.cpp`, for example:

- `Running http client: a 200 response is a value with its body...`
- `test_http_client.cpp:62:...:FAIL: Expected 0 Was -1`
- followed by the abort added in commit `72ca8f6`.

It is rare and intermittent, and occurs in WSL, Docker, and CI. Other suites' C
crash dumps are separate and out of scope.

The test uses `OneShotServer`, a loopback POSIX server that:

- creates a listener on `127.0.0.1` with port `0`;
- calls `listen()` before starting the worker thread;
- accepts one connection, reads the request, writes a fixed response, and
  closes the socket.

`HttpClient` wraps `esp_http_client_perform()` and reports transport errors
with the ESP-IDF error code (`ESP_FAIL` is `-1`).

## Buckets

Follow `.opencode/skills/plan_execution/SKILL.md` for delivery.

- [x] **1. Diagnose and reproduce the flake**
  - Confirm whether the `Expected 0 Was -1` assertion in the current source
    corresponds to `bind()`, `listen()`, `getsockname()`, or a result/status
    check, accounting for line-number differences in the failing builds.
  - Add temporary instrumentation or build with logging (not committed) to
    capture the exact failing call, return value, `errno`, and `HttpClient`
    error name when `probe()` fails.
  - Stress the `[http_client]` cases in a loop inside the Docker dev
    environment, and if possible in CI/WSL, until the failure reproduces or
    enough iterations pass to judge its frequency.
  - Inspect the `esp_http_client` host implementation and `OneShotServer` for
    races, socket reuse issues, short writes, and premature close behavior.
  - **Done when:** the failing call and error code are identified with
    evidence, and the responsible layer (test server, test setup, or
    production `HttpClient`) is named.

- [x] **2. Fix the proven root cause**
  - Apply the smallest change at the layer proven faulty in bucket 1.
  - If the cause is a test-server race (for example a response-write short
    write, lifetime/cleanup race, or handshake ordering issue), fix
    `OneShotServer` or the test setup deterministically without weakening the
    assertions.
  - If the cause is a production defect in `HttpClient`, fix it and add or
    adjust pure-logic/host tests as appropriate.
  - Do not mask the failure with retries, longer timeouts, or relaxed checks.
  - **Done when:** the change addresses the documented root cause, is
    consistent with repository C++ and CMake standards, and no unrelated code
    is modified.

- [x] **3. Verify with stress and quality gates**
  - Run a stress loop of the HTTP client host cases (many repetitions) through
    the Docker dev environment with zero failures.
  - Run the relevant host suite and then all quality gates documented in
    `quality_checks`.
  - If the diagnosis is environment-specific (WSL/CI), document the
    verification evidence and any remaining environmental caveat in
    `## Deviations`.
  - **Done when:** the stress loop passes, all quality gates pass, and the
    final diff is limited to the proven fix plus any necessary test changes.

## Deviations
