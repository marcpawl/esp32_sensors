# Spreadsheet Receiver

A Google sheet is the data store for the observed values. An Apps Script web
app, published from the sheet itself, is the only backend: the device needs no
credentials, because the deployment accepts anonymous GET and POST.

The receiver URL is a configured value in the firmware. Only the sheet's owner
needs Google credentials, and only in order to deploy the script.

## Sheet layout

Row 1 is the header row. Each header is a unique name, and a sample's named
value is written to the column whose header equals that name.

- Column A holds the timestamp of the reading, as a real date-time value whose
  display format is `yyyy-mm-dd hh:mm:ss`, 24-hour.
- Column B holds the reading named `chip`, number format `0.0`.
- Columns C onwards hold the other readings, number format `0.0`, in the order
  in which their names were first seen.

Data starts at row 2 and is kept in reverse chronological order: the newest
sample is row 2, the next newest is row 3, and so on.

The header row is right-aligned, and column A is wide enough to show the whole
date-time without truncation. Both are applied by the script on every write,
so a sheet that starts empty ends up looking the same as one that has been in
use for weeks.

The script writes to the sheet named `readings`, matched case-insensitively.
Which sheet a browser last had open is not part of the contract, and neither
is the first sheet: all other sheets are ignored and left untouched. POST
creates the `readings` sheet when no sheet with that name exists; GET stays
read-only and does not create it.

The sheet's time zone must be UTC (`File > Settings > Time zone`). The script
refuses to write to a sheet in any other zone: Sheets renders a date-time in
the sheet's own zone, so a non-UTC sheet would display a time that does not
match the value stored.

## Bootstrap

The target sheet may be missing entirely, or may be empty, when the first
POST arrives. POST creates the sheet if needed, then creates the header row
with `timestamp` in A1 and `chip` in B1, applies both formats, and writes the
sample. Columns C onwards are created only when a sample carries a name that
is not already a header.

## Actions

One deployment URL answers both GET and POST and returns JSON through
`ContentService`. Two Apps Script behaviours shape the contract:

- A successful request is answered with a `302` to
  `script.googleusercontent.com`, and the JSON body is on that redirect
  target. A caller has to follow the redirect to read it.
- A rejected request is answered with HTTP `200` and an HTML page, not with an
  error status: Apps Script cannot set a status code, and an uncaught
  exception does not produce a `500` here.

So the only reliable success test is the body. A successful body is a JSON
object with `"ok":true` and, optionally, `"latest":"<tag>"` naming the newest
stable firmware release; both GET and POST return that shape. The `latest`
key is omitted when no stable release is available or GitHub cannot be
queried, so the plain `{"ok":true}` body still succeeds. Anything else is a
failure whatever the status says. The HTML page names the fault, for example
`Error: sample 1 "chip": value must be a finite number`, which is what to log.

### Release reporting

Both GET and POST query GitHub's releases API for `marcpawl/esp32_sensors`
(one page, unauthenticated). Draft and pre-release entries are ignored, as
are tags that do not match the branch-and-date form
`v<major>.<minor>[-<patch>]-<YYYYMMDD>`. The newest remaining tag is returned
as `latest`:

```json
{"ok":true,"latest":"v0.1-20261220"}
```

If GitHub returns an error or is rate-limited, or there is no valid stable
release, the response falls back to `{"ok":true}` with no `latest` field.
The GitHub check never fails a GET or POST, because a failed reading upload
would lose samples even though the spreadsheet is healthy.

The firmware compares `latest` against its own embedded version and offers
an update only when the reported tag is strictly newer. Pre-releases are
never offered and a downgrade is refused. This one reported tag drives both
the configuration page's **Update firmware** check and, when enabled, an
automatic update after a successful readings POST; the device makes no
separate GitHub release request.

### GET

GET verifies that the deployment is reachable, public, and attached to a
spreadsheet the script can use. It performs the same read-only checks as POST
— the spreadsheet is openable and is in UTC — writes nothing, does not create
the `readings` sheet, and returns the shared success body, with `latest` when
a stable release is known:

```json
{"ok":true}
```

```json
{"ok":true,"latest":"v0.1-20261220"}
```

A non-UTC sheet therefore fails the connectivity check as well as the first
write, instead of looking healthy until data is lost.

Deployment access is not part of the script, so a GET that returns Google's
HTML login page instead of this body means the deployment is not shared with
anyone.

### POST

POST adds samples and returns the same success body as GET. The body is JSON
carrying one or more of them:

```json
{
  "samples": [
    {
      "timestamp": 1765065600,
      "sensors": [
        { "name": "chip", "value": "121.3" },
        { "name": "outside", "value": 12.4 },
        { "name": "greenhouse", "value": 24.1 }
      ]
    },
    {
      "timestamp": 1765058400,
      "sensors": [
        { "name": "chip", "value": "121.4" },
        { "name": "outside", "value": 13.4 },
        { "name": "greenhouse", "value": 20.1 }
      ]
    }
  ]
}
```

- `timestamp` is an integer number of seconds since the Unix epoch, UTC, in
  JavaScript's safe-integer range.
- Each sample is an object with a `timestamp` and an optional `sensors`.
- `sensors` is a list of `name`/`value` objects, in the order the readings
  were observed. It is a list rather than an object because that order decides
  where a new column goes, and the order of an object's members is not part of
  its meaning.
- A pair carries exactly `name` and `value`; anything else is an error.
- A `name` may not appear twice in one sample.
- A value is a finite number, or a string that parses as one; it is written as
  a number so the column format applies.
- A name may not be empty, or consist entirely of whitespace. Names are
  compared case-sensitively, so `Chip` and `chip` would be two columns.
- A name may be omitted from any sample; the corresponding cell is then left
  blank.
- `timestamp` is reserved: a name equal to it is an error, because it would
  collide with column A.

#### Order of operations

1. Take the script lock, so two concurrent POSTs cannot both decide that a
   timestamp is new.
2. Parse and validate the whole body. Nothing is written unless every sample
   is valid.
3. Read the header row, and the set of timestamps already in column A.
4. Sort the batch newest first, whatever order it arrived in.
5. Drop every sample whose timestamp is already in the sheet, and every
   duplicate later in the same batch.
6. Append a header for each new name, after the last filled header cell,
   in the order the names first appear across the batch.
7. Insert the remaining samples at row 2, newest first, so the sheet stays in
   reverse chronological order.

#### Failures

Each of these is an error, so the request is rejected and writes nothing:

- the body is not JSON, or has no `samples` array, or an empty one;
- a sample is not an object, has no `timestamp`, or has one that is not an
  integer in the safe-integer range;
- a sample's `sensors` is present but not an array;
- a name is empty, all whitespace, or `timestamp`, or appears twice in one
  sample;
- a pair has fields other than `name` and `value`;
- a value is not numeric;
- the sheet is not in the UTC time zone;
- the script lock is not obtained within 30 seconds.

## Device payload

The device posts exactly the body described under `### POST`, with no other
top-level key. The envelope that used to carry `device`, `unit`, `batt_unit`,
and `batch_size` is gone: the receiver reads only `samples`, so those fields
would be payload that nothing uses.

The readings are temperatures only:

- `chip`, the processor's own temperature;
- one name per DS18B20 sensor, from the mapping table.

Battery voltage is not reported. It has no column, and `batt_mv` is not part of
this payload; whether and how the device reports its battery is a question for
the firmware, not for the receiver.

Values are sent in degrees Celsius, as JSON numbers with one decimal place, so
`24.0` keeps its trailing zero. Internally a temperature is °C × 100 in an
int16, and the conversion rounds half away from zero:

```
sign = (v < 0) ? -1 : 1
a    = abs(v)
q    = a / 10
r    = a % 10
if (r >= 5) q += 1
result = sign * q
```

`timestamp` is an epoch second, computed on the device. The older `age_s` form
is not accepted by the receiver.

The firmware builds this body in `logic::build_json` and posts it in RUN mode.
A failed POST is retried a few times with a growing delay, and a sample that
still cannot be delivered is dropped rather than buffered.

## Code storage

The script is stored in the repository under `spreadsheet/`, in the layout
`clasp` expects:

- `spreadsheet/appsscript.json` — the manifest, including the UTC script time
  zone and the web-app entry point.
- `spreadsheet/src/logic.js` — the pure decisions: validation, duplicate
  detection, ordering, and the header and column plan.
- `spreadsheet/src/sheet.js` — the sheet I/O that applies a plan.
- `spreadsheet/src/main.js` — `doGet` and `doPost`, the lock, the GitHub
  release query, and the JSON response.
- `spreadsheet/test/logic.test.js` — Node's built-in test runner over
  `logic.js`, which has no Google dependency.
- `spreadsheet/.claspignore` — what `clasp push` must not upload: the tests,
  the OAuth client, and the artwork.

`logic.js` is written so that it both runs as a plain Apps Script file and can
be `require`d by the tests: it declares functions at the top level and exports
them only when `module` exists.

## Deployment

A container-bound Apps Script project cannot be found from its spreadsheet's
ID: Google exposes no API for that relation, and the Drive query for it fails
for bound projects. The project ID is therefore supplied by whoever deploys,
never committed, so that one user's deployment cannot overwrite another's.

The project is created once, by hand, from the sheet: `Extensions > Apps
Script`. Its ID is in the editor URL, `script.google.com/home/projects/<id>`.

Deployment is then done by `dev.py`, which reports the URLs to configure in
the firmware:

```
dev.py update spreadsheet login
dev.py update spreadsheet actions <project-id>
```

- `login` authenticates `clasp` once, with the desktop OAuth client in
  `spreadsheet/oauth-client.json`. Both the client and the token are kept out
  of the repository: the client belongs to whoever deploys.
- `actions` pushes `spreadsheet/`, creates a version, and points the project's
  web-app deployment at it. When the project has no deployment yet, one is
  created; afterwards the existing deployment is updated in place, so the
  `/exec` URL never changes and the firmware configuration does not have to be
  revisited.
- `actions` then prints the GET and POST URLs and the result of a GET, so a
  deployment that is not shared with anyone, or a sheet that is not in UTC,
  fails immediately with the setting to change.

A deployment is created once, not on every run: each new deployment has its own
URL and its own access setting, so creating one per run would both break the
configured URL and repeat the manual `Anyone` step.

Both commands run in the dev container, which is why the image carries Node
and `clasp`. See `Developer.md` for the one-time setup.
