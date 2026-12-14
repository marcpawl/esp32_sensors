# Donny console log and scrollback

**Goal.** Give the `donny.py` operator both live access to recent console
output and a durable full-session transcript — a Console pane scrollable over
the last 500 lines, plus a timestamped log written to
`/project/logs/YYYYMMDDHHMM.log` (local time at `donny.py` startup) — so
simulator behaviour can be inspected during and after a run.

**Core decision.** Split the history by medium: the TUI keeps a 500-line
scrollback ring with a scroll bar and PgUp/PgDn/mouse-wheel navigation that
stays put while new output arrives, while the log file records every console
line for the whole run (stdout `MODEL ...`, stderr logs, and sent JSON on its
own line marked `SENT `), each line prefixed `HH:MM:SS.mmm`, flushed as it
arrives, with the directory auto-created and `logs/` git-ignored. Startup
failure to create the log exits with an error.

## Background

- `scripts/donny.py` runs in the dev container, where `/project` is the
  repository root (`REPO_ROOT = Path(__file__).resolve().parents[1]`), so
  `/project/logs/` is `<REPO_ROOT>/logs/`.
- `DonnyConsole._record_console(text, sent=False)` appends every Console-pane
  line: `_read_stdout` records each stdout line, `_read_stderr` records each
  non-empty stderr line, and `send()` records the JSON sent to `donny.elf`
  with `sent=True`.
- `CONSOLE_HISTORY` is 200 today; `console_lines` is the bounded list of
  `(text, sent)` pairs and `console_snapshot()` returns a stable tuple.
- `DonnyTUI._draw()` renders the Console pane through `_draw_pane()` and
  slices `console_state[-(top_h - 2):]`, always showing the tail.
  `DonnyTUI._handle_key()` handles input; `DonnyTUI.run()` polls getch().
- `run_tui(stdscr, elf, image)` creates `DonnyConsole`, calls `start()`, runs
  the TUI, and calls `console.close()` in `finally`. `main()` validates the
  container, ELF, and `--new-nvs`, then calls `curses.wrapper(...)`.
- Simulator restarts (`auto_restart`) happen inside one `donny.py` session and
  keep using the same `DonnyConsole` instance.
- `scripts/test_donny.py` holds the stdlib `unittest` suite run by
  `./scripts/dev.py self-check`; `scripts/donny.py` is checked by
  `./scripts/dev.py pycodestyle`.
- A second `donny.py` run in the same minute would otherwise reuse the same
  filename, so an existing log is not overwritten.

## Buckets

Implementation follows `.opencode/skills/plan_execution/SKILL.md`. Work the
buckets in order, stopping for review after each.

- [x] **Bucket 1 — full-session log file.**
  - Add constants for the log directory (`REPO_ROOT / "logs"`), the filename
    format `%Y%m%d%H%M.log`, and the per-line timestamp format
    `%H:%M:%S.mmm` (milliseconds).
  - Add a helper that takes the log directory and an injectable `now`
    (default `datetime.now()`, local time), creates the directory with
    `parents=True, exist_ok=True`, and returns the path
    `<dir>/YYYYMMDDHHMM.log`. If that path already exists, pick the first
    free suffixed name such as `YYYYMMDDHHMM-1.log` instead of overwriting.
  - Give `DonnyConsole` an optional log stream (default `None` so existing
    tests and callers are unaffected) and an injectable clock for tests.
    `_record_console` writes one log line per console entry under
    `_console_lock`:
    - received line: `<HH:MM:SS.mmm> <text>`;
    - sent line: `<HH:MM:SS.mmm> SENT <text>`.
    Flush after every line so the file is usable while `donny.py` runs. The
    log is unbounded: ring trimming in `console_lines` never removes logged
    lines. `console.close()` flushes and closes the log stream.
  - In `main()`, after the existing container/ELF/NVS validation and before
    `curses.wrapper`, create and open the log file; on `OSError` exit through
    `die()` naming the failed path. Pass the path/stream through `run_tui`
    into `DonnyConsole`. Simulator restarts append to the same log.
  - Add `/logs/` to `.gitignore` with a short comment.
  - Extend `scripts/test_donny.py` with tests using `tempfile` and a fixed
    clock: directory creation, timestamped filename, collision suffix,
    received and `SENT ` line format with `HH:MM:SS.mmm`, flush visible
    before close, lines beyond `CONSOLE_HISTORY` still all logged, and an
    uncreatable log path reported as an error by `main()`.
  - **Done when:** `./scripts/dev.py pycodestyle scripts/donny.py
    scripts/test_donny.py` and `./scripts/dev.py self-check` pass; the unit
    tests cover the items above.

- [x] **Bucket 2 — 500-line console history.**
  - Raise `CONSOLE_HISTORY` to 500 and update the module docstring to
    describe the scrollable Console pane and the log file.
  - Keep the log independent of the ring: add a test recording more than 500
    lines and asserting the snapshot keeps the newest 500 while the log holds
    every line.
  - Update `ConsoleTranscriptTests.test_history_keeps_only_the_most_recent_lines`
    for the new limit (it already reads `donny.CONSOLE_HISTORY`).
  - **Done when:** the new and updated transcript tests pass under
    `./scripts/dev.py self-check`, and pycodestyle passes.

- [x] **Bucket 3 — scrollable Console pane with scroll bar.**
  - Track a monotonic line sequence in `DonnyConsole` (increment for every
    recorded line, including lines dropped from the ring) and expose the
    total count with the snapshot so the TUI can navigate the 500-line ring.
  - Add scroll state to `DonnyTUI`: follow-tail by default. PgUp
    (`curses.KEY_PPAGE`) scrolls up and PgDn (`curses.KEY_NPAGE`) scrolls
    down by one body page (`top_h - 2` rows). While scrolled away from the
    tail, anchor the view to the visible lines' absolute sequence positions
    so newly arriving output does not shift the text on screen. Scrolling
    past the newest line, or pressing End (`curses.KEY_END`), returns to
    follow-tail. Clamp the view when the ring has dropped older lines or the
    terminal is resized.
  - Enable mouse reporting in `DonnyTUI.run()` with
    `curses.mousemask(curses.ALL_MOUSE_EVENTS)` (tolerating `curses.error`)
    and handle `curses.KEY_MOUSE`: wheel-up scrolls up, wheel-down scrolls
    down, using `curses.getmouse()` and guarding button constants with
    `getattr`.
  - Draw a vertical scroll bar on the right border column of the Console
    pane whenever the transcript exceeds the visible body rows. The thumb
    covers a fraction proportional to visible rows / total ring lines and
    moves with the view position; use a visible reverse-video or block
    character over the border. Redraw the Console pane when only the scroll
    state changes, and keep reverse video on sent lines that are scrolled
    into view.
  - Extend the mocked-curses TUI tests (see `TUILayoutTests`) to cover:
    PgUp/PgDn moving the view; follow-tail by default; staying anchored when
    a new line arrives while scrolled up; End and scrolling past the newest
    line returning to follow; clamping after the ring trims; scroll bar
    present with a moving thumb on long transcripts and absent on short
    ones; sent lines still reversed when scrolled into view; mouse wheel
    handling.
  - **Done when:** the TUI tests pass under `./scripts/dev.py self-check`
    and pycodestyle passes.

## Deviations

