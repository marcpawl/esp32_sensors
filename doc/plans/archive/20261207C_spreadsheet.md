# Spreadsheet receiver: Apps Script, deployment, and docs

## Goal

Turn a Google Sheet into the device's data store through an Apps Script web app
whose contract is defined in `doc/spreadsheet.md`, and add the `dev.py`
commands that deploy it to a script project the caller names, so no deployment
identifier is ever committed.

## Core decision

The script, not its callers, owns the sheet contract: it validates a whole
batch before writing, sorts it newest first, ignores duplicate timestamps,
creates columns for new names, and fails loudly with an HTML error page
instead of repairing bad input. The script project ID is supplied per run,
because Google exposes no API to find a bound project from its spreadsheet and
a committed ID would let one user's deploy overwrite another's sheet.

## Scope

In scope:

- The Apps Script in `spreadsheet/`, with pure logic that runs under Node.
- Node and `clasp` in the dev image, and a rebuilt, republished image tag.
- `dev.py update spreadsheet login` and `dev.py update spreadsheet actions`.
- The device payload format, documented in `doc/spreadsheet.md`.
- `doc/spreadsheet.md`, the `Specification.md` reference to it, and the
  developer setup notes.

Out of scope:

- Firmware changes. Producing the payload documented in `spreadsheet.md` —
  epoch seconds instead of `age_s`, the name/value list, no envelope, and no
  battery field — is a separate plan.
- Changing the sheet by hand, or migrating data between sheets.
- Any credential in the repository other than the shared, non-confidential
  desktop OAuth client described in bucket 4.

## Background

### Existing documents

- `doc/spreadsheet.md` — the receiver contract, and the device payload format.
- `doc/Specification.md` §9 is now a pointer to it; the old payload example,
  column table, and receiver action are gone. Their removal also deleted the
  device's payload envelope and the temperature rounding rule, so
  `spreadsheet.md` carries a `## Device payload` section instead: no envelope
  keys, temperatures only, one decimal with round-half-away-from-zero. The
  firmware that must produce that payload is out of scope here.

### Why the sensors are a list

A batch names its readings in a list of `name`/`value` objects, not an object,
because a column's position is decided by the order a name is first seen, and
member order carries no meaning in a JSON object. A list makes the order
explicit, and it lets a firmware payload builder keep the observation order
without relying on a JSON library's map ordering.

### Why a bound project is not discoverable

Apps Script has no API that maps a spreadsheet to its bound script project, and
the Drive query `'<fileId>' in parents` with the script MIME type fails for
bound projects. `clasp` needs the project ID, so the caller supplies it: it is
in the editor URL, `script.google.com/home/projects/<id>`.

### Why a deployment is updated, not recreated

Each Apps Script deployment has its own `/exec` URL and its own access
setting. Creating one per `actions` run would change the URL the firmware is
configured with, and would repeat the manual `Anyone` step every time. clasp 3
updates a deployment in place (`update-deployment`, or `create-deployment
--deploymentId`), so the plan does that and creates one only when the project
has none.

### Why the container needs Node

`clasp` is a Node CLI and the pinned image has no Node. The logic tests use
Node's built-in runner, so the same dependency serves both.

### Sheet time zone

Sheets renders a date-time value in the *sheet's* time zone. Apps Script cannot
set it, so the script checks `Spreadsheet.getSpreadsheetTimeZone()` and throws
when it is not UTC, naming `File > Settings > Time zone`. Accept `Etc/UTC`,
`UTC`, `GMT`, and `Etc/GMT` as UTC.

### Concurrency

`LockService.getScriptLock()` serialises executions of one script. A POST takes
the lock with a 30 s timeout before reading column A, so two simultaneous
POSTs cannot both conclude that a timestamp is new. A lock timeout is an error.

## Setup

- [x] Cut `devpy/spreadsheet` from `v0.1`.
- [x] Write `doc/spreadsheet.md` with the contract.
- [x] Trim `Specification.md` §9 to a pointer at it, and remove open question
      11, which the contract answers.

## Buckets

### 1. Node and `clasp` in the dev image

- [x] Update `docker/Dockerfile`.
  - Install Node 20 from NodeSource with a pinned setup script, not from the
    base image's apt: Ubuntu 22.04 ships Node 12, which has no usable
    `node --test`. Add the repository key and source list, then `apt-get
    install nodejs`, which also provides `npm`.
  - `npm install -g @google/clasp@<exact version>` with the version pinned, not
    a range, then remove the npm cache in the same layer.
  - Add both to the comment block that lists the project tooling.
- [x] Rebuild and publish the image.
  - Bump `image:` in `docker/docker-compose.yml` to
    `marcpawl/esp-idf:20261207`.
  - Rebuild with `docker compose build`, push the tag, and update every
    document that names the image tag.
- [x] Confirm a fresh container reports a Node version of 20 or newer,
      `clasp --version`, and `node --test --help`.

**Done when:** a pulled container built from the new image runs both commands,
and the existing gates pass unchanged.

### 2. Pure logic and Node tests

- [x] Add `spreadsheet/src/logic.js` with no Google dependency.
  - Constants: `TIMESTAMP_KEY = 'timestamp'`, `CHIP_KEY = 'chip'`,
    `TIME_FORMAT = 'yyyy-mm-dd hh:mm:ss'`, `VALUE_FORMAT = '0.0'`.
  - `parsePayload(text)` returns
    `{samples: [{timestamp, sensors: [{name, value}]}]}`.
    - Reject text that is not JSON, an object without a `samples` array, and an
      empty array, each with a message naming the fault.
    - `timestamp` must be an integer number of seconds inside JavaScript's
      safe-integer range; reject a string, a float, an out-of-range value, and
      a missing value. Every sample must be an object.
    - `sensors` must be an array when present; a missing or empty array means a
      sample with no values. A non-array value is rejected.
    - A pair is an object with exactly the fields `name` and `value`; an extra
      or missing field is rejected.
    - Names are compared case-sensitively everywhere.
    - A name must be a non-empty string with at least one non-whitespace
      character, must not be `timestamp`, and must not repeat within one
      sample.
    - A value must be a finite number or a numeric string; store it as a
      number. Reject `null`, booleans, and non-numeric strings.
    - Preserve the order of the pairs in each sample.
  - `planWrite(headers, existingTimestamps, samples)` is pure and returns
    `{headers, rows, skipped}`.
    - `headers` is the full header row after any appends; an empty input means
      the bootstrap headers `['timestamp', 'chip']`.
    - A new name is appended after the last non-empty header cell, in the order
      it first appears while walking the batch, sample by sample and pair by
      pair.
    - `rows` is newest first, regardless of the order received, and each row
      maps each name that sample carries to its value, leaving an unmentioned
      name absent.
    - A sample whose timestamp is in `existingTimestamps` is counted in
      `skipped` and omitted; duplicate timestamps later in the batch are
      skipped too.
    - `existingTimestamps` is a `Set` of integer seconds.
  - Export only when `module` exists, so the same file runs as an Apps Script
    file:

    ```js
    if (typeof module !== 'undefined') {
      module.exports = { parsePayload, planWrite, /* ... */ };
    }
    ```

- [x] Add `spreadsheet/test/logic.test.js` using `node:test` and
      `node:assert/strict`, covering at least:
  - a valid body with several samples;
  - numeric strings coerced to numbers;
  - each rejection listed above;
  - an empty sheet bootstrapping `timestamp`, `chip`;
  - a new name appended after the last filled header;
  - a missing name leaving that sample's value absent;
  - a name repeated within one sample rejected;
  - unsorted input producing newest-first rows;
  - a timestamp already in the sheet, and one repeated inside the batch.

- [x] Add `dev.py test-spreadsheet`.
  - Run `node --test test` in `spreadsheet/` inside the container, through the
    existing `compose_run` helper.
  - Register it in `COMMANDS`, give it a one-line docstring, and add it to the
    bash completion if the script enumerates commands separately.
  - Call it from `qc` after the host suites.

**Done when:** `dev.py test-spreadsheet` passes, and removing a rule from
`logic.js` makes the matching case fail.

### 3. Sheet I/O and the web app handlers

- [x] Add `spreadsheet/appsscript.json`.
  - `runtimeVersion: "V8"`, `timeZone: "Etc/UTC"`,
    `exceptionLogging: "STACKDRIVER"`.
  - Web app: `executeAs: "USER_DEPLOYING"`. Do not rely on an `access` value in
    the manifest; deployment access is set in the UI and verified in bucket 4.

- [x] Add `spreadsheet/src/sheet.js`, the only file that touches `Spreadsheet`.
  - `assertUtc_(spreadsheet)` throws when the sheet's time zone is not one of
    the accepted UTC spellings, naming the setting to change.
  - `readHeaders_(sheet)` returns the header row up to the last non-empty cell.
  - `readTimestamps_(sheet)` returns a `Set` of integer seconds, converting
    each date-time value in column A with `Math.floor(date.getTime() / 1000)`.
    Skip the header cell and any cell that is not a date, so a hand-edited row
    cannot be read as epoch zero.
  - `applyPlan_(sheet, plan)`, in this order:
    - append headers with `setValue` and apply `VALUE_FORMAT` to their data
      columns, `TIME_FORMAT` to the timestamp column;
    - insert `plan.rows.length` rows at row 2 with `insertRowsBefore`, and do
      nothing when that count is zero;
    - write the block with one `setValues` call at A2 covering every row: a
      `Date` built from `timestamp * 1000` in column A, the value or `''` for
      each header;
    - apply `TIME_FORMAT` to A2:A and `VALUE_FORMAT` to the rest of the
      written range, so a later manual edit cannot inherit General format;
    - right-align the header row and set column A to 160 px, which is what
      the scratch run asked for once it could see the sheet.
  - Keep every range computed from the header list, never hard-coded to
    columns A and B.

- [x] Add `spreadsheet/src/main.js`.
  - Both handlers open the active spreadsheet and call `assertUtc_` first, so
    GET fails on a non-UTC sheet just as POST does. GET never writes.
  - `doGet` then returns `ContentService.createTextOutput('{"ok":true}')` with
    `MimeType.JSON`.
  - `doPost(e)` takes the script lock with a 30 s timeout, runs
    `parsePayload`, the two reads, `planWrite`, and `applyPlan_`, releases the
    lock in `finally`, and returns the same body as `doGet`.
  - Never catch an error: an uncaught throw is the documented rejection
    (an HTML page with the message, not an error status).

- [x] Add `spreadsheet/.claspignore` excluding `test/**`, `oauth-client.json`,
      and `*.md`. `clasp push` uploads everything else in `spreadsheet/`, so
      the OAuth client must be named explicitly; leaving it out would copy it
      into the script project.

**Done when:** `clasp push` accepts the project without warnings and the
editor shows no syntax errors. This DoD needs a scratch script project, which
the user supplies; it is checked by hand with `clasp` before bucket 4 exists,
and the full contract is exercised again in bucket 6.

### 4. `dev.py update spreadsheet ...`

- [x] Add the nested subcommands.
  - `update` -> `spreadsheet` -> `login` and `actions <project-id>`, plus the
    `NESTED_COMPLETIONS` entries so bash completion walks the phrase.
  - `actions` takes `--dry-run`, which reports the steps without pushing.

- [x] Add `spreadsheet/oauth-client.json`, the shared desktop OAuth client.
  - The repository owner supplies the file from the Google Cloud console; the
    implementation cannot create it. It is not a confidential secret for an
    installed app, which is why it is committed.
  - The Apps Script API must be enabled on that Cloud project; `login` fails
    with a message naming that switch when it is not.
  - Add `spreadsheet/.clasp.json` to `.gitignore`, along with any deployment
    output file, if the pinned `clasp` needs one.

- [x] Persist the `clasp` token.
  - Add `${HOME}/.cache/esp32dev/clasprc.json:/home/dev/.clasprc.json` to
    `docker/docker-compose.yml`, and create the host file when it is missing,
    the way the VS Code server cache is created.
  - Document that a container running with a different uid has `HOME=/tmp`, so
    the token is then per container.

- [x] Implement `cmd_update_spreadsheet_login()`.
  - Check `clasp` and the client file exist, then run
    `clasp login --no-localhost --creds oauth-client.json` in the container, so
    the copy-and-paste flow works without a forwarded port.
  - Print the URL it expects the user to open and where the token is stored.

- [x] Implement `cmd_update_spreadsheet_actions(project_id, dry_run)`.
  - Validate the ID with a pure helper, `^[A-Za-z0-9_-]{10,}$`.
  - In `spreadsheet/`, run `clasp push --force` and `clasp create-version`;
    write a project-scoped `.clasp.json` at run time if the pinned `clasp` has
    no `--project` option. Record in `## Deviations` which of the two was used.
  - Then update the deployment, never create a second one:
    - `clasp list-deployments` lists the project's deployments; a web-app
      deployment that is not `@HEAD` is the one to keep.
    - Update it with `clasp update-deployment <id>` (clasp 3), or
      `clasp create-deployment --deploymentId <id> --versionNumber <n>`, which
      is the same operation. Updating keeps the `/exec` URL and its access
      setting, so the firmware configuration survives every re-deploy.
    - Only when no deployment exists is one created, and the command then says
      that `Who has access: Anyone` must be set once.
  - Pass `--json` to the clasp commands and parse the JSON, rather than
    scraping the human-readable text. Extract the `/exec` URL with a pure
    helper matching `https://script.google.com/macros/s/[A-Za-z0-9_-]+/exec`,
    and fail clearly if no deployment yields one.
  - Print, on separate lines, `GET <url>` and `POST <url>`, then GET the URL.
    - Follow the redirect and require the JSON body `{"ok":true}`; print
      `Connectivity: ok`. Do not require status 200: a deployment answers
      `302` to `script.googleusercontent.com`, and a rejection answers `200`
      with an HTML page.
    - An HTML body, a redirect to `accounts.google.com`, or a non-200 status
      is an error whose message names `Deploy > Manage deployments > Who has
      access: Anyone`. A rejected body naming the sheet's time zone is
      reported with `File > Settings > Time zone` as the fix.
  - Print the script editor URL for the project, so a failed deploy is one
    click from the fix.

- [x] Cover the pure helpers and the parser in `scripts/dev.py` tests
      (`test_dev.py`): ID validation, URL extraction, the compose command line,
      and that `update spreadsheet --help` lists both phrases.

**Done when:** `dev.py self-check`, `dev.py pycodestyle` and `--help` pass, and
a real run prints both URLs and a successful connectivity line.

### 5. Documentation

- [x] Add a "Google Sheets receiver" section to `doc/Developer.md`.
  - One-time setup: the committed OAuth client, enabling the Apps Script API,
    creating the bound project from the sheet, `login`, then `actions`.
  - The sheet's time zone must be UTC.
  - After the first deploy, set `Who has access: Anyone` on the deployment.
  - Copy the printed POST URL into the firmware configuration.
  - `dev.py test-spreadsheet` for the logic, which needs no Google account.
- [x] Update `docker/AGENTS.md` and any image-tag reference for the new tag and
      the added tooling.
- [x] Document the two `update spreadsheet` phrases in `scripts/AGENTS.md`, and
      the `test-spreadsheet` suite in the root `AGENTS.md` testing section.
- [x] Re-read `doc/spreadsheet.md` against the implementation and correct it.

**Done when:** the markdown gate passes, no document promises something the
code does not do, and a developer who has never deployed can follow the
section.

### 6. Live verification and archive

- [x] Run the contract against a scratch sheet and record the result in this
      plan. The user runs this bucket: it needs their sheet, their script
      project ID, and their `clasp` login.
  - empty sheet, first POST creates A and B and formats them;
  - GET returns `{"ok":true}`;
  - a repeated timestamp writes no row;
  - a new name appends a column, in first-seen order;
  - a sample missing a name leaves that cell blank;
  - unsorted samples land newest first;
  - invalid JSON, a blank name, a name repeated in one sample, and a
    non-integer timestamp each return an HTML error page and write nothing;
  - a sheet whose time zone is not UTC is rejected with the setting named,
    and GET fails the same way;
  - running `actions` a second time leaves the `/exec` URL unchanged.
- [x] Move this plan to `doc/plans/archive/` once every bucket is ticked.

**Done when:** every case above behaves as written, and the firmware team has
the two URLs.

#### Result

Run against a scratch sheet owned by the repository owner, at deployment
`AKfycbyH7vjP-_Ns_7zuIwvk0lvaihIUHBo__IhzDFVzn4KAD1hGsRv8iwkClOjbynYsWJbAig`
(version 7):

- `GET` answers `302` to `script.googleusercontent.com`, whose body is
  `{"ok":true}`; the sheet's own scratch rows are newest first under the
  headers `timestamp`, `chip`, `outside`, `greenhouse`.
- First-seen order, blanks, replay skipping, formats, the right-aligned
  header and the 160 px timestamp column were all confirmed in the sheet.
- Every rejection answered `200` with an HTML page naming the fault, and
  added no row: measured for invalid JSON, a blank name, a repeated name, a
  non-integer timestamp, a non-numeric value, a missing timestamp, and an
  empty `samples` array.
- A non-UTC sheet (`America/Danmarkshavn`) was rejected by both verbs with
  `the sheet's time zone is "America/Danmarkshavn"; set File > Settings >
  Time zone to UTC (Etc/UTC)`. Setting the zone back to UTC restored writes
  with no redeploy, because the check runs per request.
- `actions` was run twice and the deployment moved `@6` to `@7` with the URL
  above unchanged.

The scratch sheet is disposable and can be deleted; nothing in the repository
points at it.

## Deviations` which of the two was used.
  - Then update the deployment, never create a second one:
    - `clasp list-deployments` lists the project's deployments; a web-app
      deployment that is not `@HEAD` is the one to keep.
    - Update it with `clasp update-deployment <id>` (clasp 3), or
      `clasp create-deployment --deploymentId <id> --versionNumber <n>`, which
      is the same operation. Updating keeps the `/exec` URL and its access
      setting, so the firmware configuration survives every re-deploy.
    - Only when no deployment exists is one created, and the command then says
      that `Who has access: Anyone` must be set once.
  - Pass `--json` to the clasp commands and parse the JSON, rather than
    scraping the human-readable text. Extract the `/exec` URL with a pure
    helper matching `https://script.google.com/macros/s/[A-Za-z0-9_-]+/exec`,
    and fail clearly if no deployment yields one.
  - Print, on separate lines, `GET <url>` and `POST <url>`, then GET the URL.
    - Follow the redirect and require the JSON body `{"ok":true}`; print
      `Connectivity: ok`. Do not require status 200: a deployment answers
      `302` to `script.googleusercontent.com`, and a rejection answers `200`
      with an HTML page.
    - An HTML body, a redirect to `accounts.google.com`, or a non-200 status
      is an error whose message names `Deploy > Manage deployments > Who has
      access: Anyone`. A rejected body naming the sheet's time zone is
      reported with `File > Settings > Time zone` as the fix.
  - Print the script editor URL for the project, so a failed deploy is one
    click from the fix.

- [x] Cover the pure helpers and the parser in `scripts/dev.py` tests
      (`test_dev.py`): ID validation, URL extraction, the compose command line,
      and that `update spreadsheet --help` lists both phrases.

**Done when:** `dev.py self-check`, `dev.py pycodestyle` and `--help` pass, and
a real run prints both URLs and a successful connectivity line.

### 5. Documentation

- [x] Add a "Google Sheets receiver" section to `doc/Developer.md`.
  - One-time setup: the committed OAuth client, enabling the Apps Script API,
    creating the bound project from the sheet, `login`, then `actions`.
  - The sheet's time zone must be UTC.
  - After the first deploy, set `Who has access: Anyone` on the deployment.
  - Copy the printed POST URL into the firmware configuration.
  - `dev.py test-spreadsheet` for the logic, which needs no Google account.
- [x] Update `docker/AGENTS.md` and any image-tag reference for the new tag and
      the added tooling.
- [x] Document the two `update spreadsheet` phrases in `scripts/AGENTS.md`, and
      the `test-spreadsheet` suite in the root `AGENTS.md` testing section.
- [x] Re-read `doc/spreadsheet.md` against the implementation and correct it.

**Done when:** the markdown gate passes, no document promises something the
code does not do, and a developer who has never deployed can follow the
section.

### 6. Live verification and archive

- [x] Run the contract against a scratch sheet and record the result in this
      plan. The user runs this bucket: it needs their sheet, their script
      project ID, and their `clasp` login.
  - empty sheet, first POST creates A and B and formats them;
  - GET returns `{"ok":true}`;
  - a repeated timestamp writes no row;
  - a new name appends a column, in first-seen order;
  - a sample missing a name leaves that cell blank;
  - unsorted samples land newest first;
  - invalid JSON, a blank name, a name repeated in one sample, and a
    non-integer timestamp each return an HTML error page and write nothing;
  - a sheet whose time zone is not UTC is rejected with the setting named,
    and GET fails the same way;
  - running `actions` a second time leaves the `/exec` URL unchanged.
- [x] Move this plan to `doc/plans/archive/` once every bucket is ticked.

**Done when:** every case above behaves as written, and the firmware team has
the two URLs.

## Deviations

### Bucket 4 — one version per run, and a run-time binding

- **What changed:** `actions` no longer runs `clasp create-version`. It uses a
  run-time `spreadsheet/.clasp.json` rather than a `--project` flag, and
  `spreadsheet/oauth-client.json` stays untracked.
- **Why:** `update-deployment` creates a version of its own, so the explicit
  step produced two versions per run, the first of them orphaned. A
  `.clasp.json` is the form clasp 3.4.1 is known to honour here; the
  `--project` fallback was never needed. The owner's client is a real
  credential and committing it should not happen as a side effect.
- **Resolved:** the deployment moved from `@6` to `@7` with one new version.
  Committing the OAuth client remains an explicit decision.

### Scratch run — header alignment and column width

- **What changed:** `applyFormats_` now right-aligns the header row and sets
  column A to 160 px; the plan only asked for number formats.
- **Why:** the first real sheet showed a left-aligned header and a timestamp
  column too narrow to read. Sheets has no auto-fit callable from Apps Script,
  so the width is explicit, and putting both in the script means a fresh sheet
  is never wrong.
- **Resolved:** accepted; `doc/spreadsheet.md` states both rules, and the
  redeploy reuses the same deployment so the URL is unchanged.

### Scratch run — the web app does not use error status codes

- **What changed:** the contract said success is `200` and a rejected request
  is HTTP `500`. Measured against the scratch deployment, success is a `302`
  to `script.googleusercontent.com` whose target carries `{"ok":true}`, and a
  rejection is HTTP `200` with an HTML page reading
  `Error: sample 1 "chip": value must be a finite number`.
- **Why:** Apps Script cannot set a status code, and an uncaught exception
  from a web app is rendered as a `200` page rather than a `500`.
- **Resolved:** `doc/spreadsheet.md` now makes the body the only success test
  and says to follow the redirect; bucket 4 verifies the body, not the status;
  bucket 6 checks for an HTML error page instead of a 500. The follow-on
  firmware plan has to parse the body rather than trust the HTTP status.

### Bucket 4 (in progress) — token persistence landed early

- **What changed:** the `clasp` token mount and
  `_ensure_clasp_credentials_file` were implemented ahead of the rest of
  bucket 4, and `spreadsheet/oauth-client.json` is git-ignored for now.
- **Why:** the manual scratch-sheet run needs a login that outlives the
  ephemeral `compose run --rm` container that performs it. Committing the
  OAuth client stays a deliberate decision rather than something a blanket
  `git add` picks up.
- **Resolved:** the remainder of bucket 4 (the two commands) is unchanged;
  committing the OAuth client is revisited when the owner supplies it.

### Bucket 3 — the target sheet and the manifest's access value

- **What changed:** the script writes to the spreadsheet's first sheet, not
  the active one, and `doc/spreadsheet.md` now says so. `appsscript.json`
  also carries `webapp.access: ANYONE_ANONYMOUS`, although the plan said not
  to rely on a manifest value.
- **Why:** the active sheet is whatever the owner last viewed, so writing
  there would make the target drift; the first sheet is deterministic. The
  manifest value may save a manual step when `clasp` creates the deployment,
  and bucket 4 still verifies access with a GET either way.
- **Resolved:** accepted; the manifest's value is a convenience, not the
  contract.

### Bucket 3 — definition of done deferred

- **What changed:** `clasp push` and a hand POST against a scratch sheet were
  not run, because they need a script project and a login that belong to the
  user.
- **Why:** the bucket's DoD names a scratch script project supplied by the
  user.
- **Resolved:** the syntax of every script file is checked with `node
  --check`, and the full contract is exercised in bucket 6, which is already
  the user's run.

### Bucket 2 — cell layout and header validation

- **What changed:** `planCells(plan)` was added to `logic.js` and is now
  covered by tests; the plan put cell building in `sheet.js`.
- **Why:** the timestamp-to-milliseconds conversion and the blank-cell rule
  are decisions, not I/O, so they are testable without a sheet. `sheet.js`
  becomes a thin `setValues` call around the result.
- **Resolved:** locked in by `test/logic.test.js`; bucket 3 consumes it.

### Bucket 2 — malformed header rows

- **What changed:** `planWrite` now rejects a header row that does not start
  with `timestamp`, repeats a name, or contains a blank. `readHeaders_`
  (bucket 3) will therefore stop at the first blank cell, rather than run to
  the last non-empty one as the plan said.
- **Why:** appending columns after a gap would put a new name beyond a blank
  header, where the next read would not find it; a foreign sheet without
  `timestamp` in A would otherwise receive device rows.
- **Resolved:** accepted as the contract; the bucket 3 wording is superseded
  by this entry.
