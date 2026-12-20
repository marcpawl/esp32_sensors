/**
 * The only file that talks to the spreadsheet.
 *
 * Everything here is I/O around a plan from `logic.js`: the decisions about
 * what to write are already made, so this file is deliberately mechanical.
 * It relies on the Apps Script globals `Spreadsheet`, `Range`, `Date`, and on
 * the constants and helpers declared in `logic.js`, which share the same
 * global scope in a script project.
 */

/** Time-zone spellings that mean UTC. */
const UTC_TIME_ZONES = ['Etc/UTC', 'UTC', 'GMT', 'Etc/GMT'];

/** Width in pixels that shows a whole `yyyy-mm-dd hh:mm:ss` timestamp. */
const TIMESTAMP_COLUMN_WIDTH = 160;

/**
 * Reject a sheet whose time zone is not UTC.
 *
 * Sheets renders a date-time in the *sheet's* zone, and Apps Script cannot
 * change it, so a non-UTC sheet would display a time that does not match the
 * stored value. Failing here is better than writing data nobody can read.
 *
 * @param {Spreadsheet} spreadsheet
 */
function assertUtc_(spreadsheet) {
  const timeZone = spreadsheet.getSpreadsheetTimeZone();
  if (UTC_TIME_ZONES.indexOf(timeZone) === -1) {
    throw new Error(
      'the sheet\'s time zone is "' + timeZone + '"; set ' +
      'File > Settings > Time zone to UTC (Etc/UTC)'
    );
  }
}

/**
 * The sheet this script writes to.
 *
 * The sheet named `readings`, matched case-insensitively, not the first or
 * active sheet. POST creates it on demand when no sheet has that name; GET
 * never calls this function, so a connectivity check stays read-only.
 *
 * @param {Spreadsheet} spreadsheet
 * @return {Sheet}
 */
function targetSheet_(spreadsheet) {
  for (const sheet of spreadsheet.getSheets()) {
    if (isTargetSheetName(sheet.getName())) {
      return sheet;
    }
  }
  return spreadsheet.insertSheet(TARGET_SHEET_NAME);
}

/**
 * The header row, ending at the first blank cell.
 *
 * Stopping at a blank rather than running to the last non-empty cell keeps a
 * new name from being appended beyond a gap, where the next read would not
 * find it. `planWrite` rejects a gap for the same reason.
 *
 * @param {Sheet} sheet
 * @return {Array<string>} empty when the sheet has no header row yet
 */
function readHeaders_(sheet) {
  const width = Math.max(sheet.getLastColumn(), 1);
  const values = sheet.getRange(1, 1, 1, width).getValues()[0];
  const headers = [];
  for (const value of values) {
    const name = String(value === null ? '' : value).trim();
    if (name === '') {
      break;
    }
    headers.push(name);
  }
  return headers;
}

/**
 * The timestamps already in column A, as epoch seconds.
 *
 * The header and any non-date cell are skipped: a hand-typed 'yesterday' in
 * column A must not read as epoch zero and swallow a real sample.
 *
 * @param {Sheet} sheet
 * @return {Set<number>}
 */
function readTimestamps_(sheet) {
  const existing = new Set();
  const lastRow = sheet.getLastRow();
  if (lastRow < 2) {
    return existing;
  }
  const values = sheet.getRange(2, 1, lastRow - 1, 1).getValues();
  for (const row of values) {
    const cell = row[0];
    if (cell instanceof Date) {
      existing.add(Math.floor(cell.getTime() / 1000));
    }
  }
  return existing;
}

/**
 * Apply the presentation rules: both column formats, a right-aligned header,
 * and a timestamp column wide enough for the whole date-time.
 *
 * Applied after the write, over the whole used range, so a later manual edit
 * inherits the format instead of reverting the column to General.
 *
 * @param {Sheet} sheet
 * @param {Array<string>} headers the header row after any appends
 */
function applyFormats_(sheet, headers) {
  const rows = Math.max(sheet.getLastRow(), 1);
  sheet.getRange(1, 1, rows, 1).setNumberFormat(TIME_FORMAT);
  if (headers.length > 1) {
    sheet.getRange(1, 2, rows, headers.length - 1)
        .setNumberFormat(VALUE_FORMAT);
  }
  sheet.getRange(1, 1, 1, headers.length).setHorizontalAlignment('right');
  sheet.setColumnWidth(1, TIMESTAMP_COLUMN_WIDTH);
}

/**
 * Write a plan: new headers, then the rows at the top, then the formats.
 *
 * @param {Sheet} sheet
 * @param {Array<string>} currentHeaders the header row as read
 * @param {{headers: Array<string>, skipped: number,
 *     rows: Array<{timestamp: number, values: Object<string, number>}>}} plan
 */
function applyPlan_(sheet, currentHeaders, plan) {
  const newHeaders = plan.headers.slice(currentHeaders.length);
  if (newHeaders.length > 0) {
    const firstColumn = currentHeaders.length + 1;
    sheet.getRange(1, firstColumn, 1, newHeaders.length)
        .setValues([newHeaders]);
  }

  if (plan.rows.length > 0) {
    sheet.insertRowsBefore(2, plan.rows.length);
    const values = planCells(plan).map(function(row) {
      return row.map(function(cell, index) {
        return index === 0 ? new Date(cell) : cell;
      });
    });
    sheet.getRange(2, 1, values.length, plan.headers.length).setValues(values);
  }

  applyFormats_(sheet, plan.headers);
}
