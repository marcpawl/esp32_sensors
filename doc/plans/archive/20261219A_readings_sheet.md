Goal: Sensor readings POSTed to the deployment are written to the sheet named
`readings` (matched case-insensitively), with GET remaining read-only, the
sheet and its header row created on POST when absent, and other sheets,
including the current first sheet, left untouched. Update the JavaScript and
docs; leave `spreadsheet/appsscript.json` unchanged.

Core decision: The write target is resolved by case-insensitive name
`readings` instead of position (first sheet), with lazy creation confined to
POST.

## Buckets

Implementation follows `.opencode/skills/plan_execution/SKILL.md`. Stop for
review after each bucket.

- [x] 1. Write readings to the named sheet and add matching tests
  - In `spreadsheet/src/logic.js`, add `TARGET_SHEET_NAME = 'readings'` and a
    pure `isTargetSheetName(name)` helper that compares the name
    case-insensitively to `TARGET_SHEET_NAME`. Export it in the guarded
    `module.exports` block. Do not trim names; sheet names keep their exact
    spelling.
  - In `spreadsheet/src/sheet.js`, replace the positional `targetSheet_` with
    a lookup that scans `spreadsheet.getSheets()` and returns the first sheet
    whose `getName()` satisfies `isTargetSheetName`. If no sheet matches,
    create and return `spreadsheet.insertSheet(TARGET_SHEET_NAME)`. When a
    differently-cased sheet such as `Readings` already exists, use it and do
    not create another. Update the JSDoc to state this contract.
  - Keep `doGet` read-only: it must not call the target-sheet lookup or create
    a sheet. In `spreadsheet/src/main.js`, call `targetSheet_` only in the
    `doPost` write path, still inside the script lock. Update comments that
    describe sheet selection. Leave all other sheets untouched; no migration,
    rename, or clear is performed.
  - Add tests to `spreadsheet/test/logic.test.js` for
    `isTargetSheetName`: exact `readings`, mixed case such as `Readings` and
    `READINGS`, non-matches such as `Sheet1` and `readings2`, and a name with
    surrounding whitespace not matching.
  - Keep `spreadsheet/appsscript.json` unchanged; it is only the Apps Script
    manifest and has no target-sheet field.
  - Definition of done: `./scripts/dev.py test-spreadsheet` passes,
    per-file `node --check` succeeds for `spreadsheet/src/logic.js`,
    `spreadsheet/src/sheet.js`, and `spreadsheet/src/main.js`, and
    `git diff -- spreadsheet/appsscript.json` is empty.

- [x] 2. Update the spreadsheet receiver documentation
  - In `doc/spreadsheet.md`, replace the statement that the script writes to
    the first sheet with the named-sheet contract: writes target the sheet
    named `readings`, matched case-insensitively, and POST creates it when
    absent. Explain that GET remains read-only and does not create the sheet,
    that a newly created sheet is bootstrapped with the normal header row, and
    that all other sheets are ignored and untouched.
  - In the Bootstrap section, say the target sheet, not "the sheet", is
    created or bootstrapped on the first POST when needed.
  - Update any remaining comments or prose outside `doc/plans/` that describe
    the target as the first sheet.
  - Definition of done: Markdown prose stays under 80 columns; a search of
    live files (excluding `doc/plans/`) finds no statement that readings go
    to the first sheet; `./scripts/dev.py test-spreadsheet` still passes; and
    `spreadsheet/appsscript.json` remains unchanged.

## Deviations
