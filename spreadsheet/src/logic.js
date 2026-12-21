/**
 * Pure decisions for the spreadsheet receiver.
 *
 * Validation, duplicate detection, ordering, and column placement all live
 * here, so they can be tested without a sheet or a Google login. Nothing in
 * this file touches Spreadsheet, Drive, or ContentService.
 *
 * The file runs unchanged as an Apps Script file, where every top-level
 * declaration is a global, and under `node --test`, which `require`s it. That
 * is why the export is guarded: `module` does not exist in Apps Script.
 */

const TIMESTAMP_KEY = 'timestamp';
const CHIP_KEY = 'chip';
const TARGET_SHEET_NAME = 'readings';
const TIME_FORMAT = 'yyyy-mm-dd hh:mm:ss';
const VALUE_FORMAT = '0.0';

/** GitHub repository whose releases the firmware watches. */
const RELEASE_REPOSITORY = 'marcpawl/esp32_sensors';

/**
 * Release tags are `<version branch>-<UTC date>`, for example
 * `v0.1-20261220`. Keep this in step with the firmware's release parser.
 */
const RELEASE_TAG_PATTERN =
  /^v(\d+)\.(\d+)(?:\.(\d+))?-(\d{4})(\d{2})(\d{2})$/;

/**
 * Throw a message that names the fault, so the 500 an Apps Script web app
 * returns to the device carries the reason in its body.
 *
 * @param {string} message
 */
function reject(message) {
  throw new Error(message);
}

/**
 * Whether a sheet name is the target sheet, compared case-insensitively.
 *
 * @param {*} name
 * @return {boolean}
 */
function isTargetSheetName(name) {
  return typeof name === 'string' &&
    name.toLowerCase() === TARGET_SHEET_NAME;
}

/**
 * Whether a value is a release tag in the branch-and-date form.
 *
 * Numeric components must fit the firmware's 32-bit parser, and the date
 * must name a real month and day. Prerelease-looking suffixes do not parse.
 *
 * @param {*} value
 * @return {boolean}
 */
function isReleaseTag(value) {
  if (typeof value !== 'string') {
    return false;
  }
  const match = RELEASE_TAG_PATTERN.exec(value);
  if (!match) {
    return false;
  }
  for (let index = 1; index <= 3; ++index) {
    if (match[index] !== undefined &&
        Number(match[index]) > 0xFFFFFFFF) {
      return false;
    }
  }
  const year = Number(match[4]);
  const month = Number(match[5]);
  const day = Number(match[6]);
  return year !== 0 && month >= 1 && month <= 12 &&
    day >= 1 && day <= 31;
}

/**
 * Pick the latest stable release tag from GitHub's releases JSON.
 *
 * GitHub lists releases newest first by creation time, so the first entry
 * that is not a draft or pre-release and carries a well-formed tag wins.
 * Entries with any other shape are ignored rather than failing the request.
 *
 * @param {*} releases parsed GitHub releases response
 * @return {?string} the tag, or null when no stable release is available
 */
function selectLatestRelease(releases) {
  if (!Array.isArray(releases)) {
    return null;
  }
  for (const release of releases) {
    if (!isPlainObject(release) ||
        release.draft === true || release.prerelease === true) {
      continue;
    }
    if (isReleaseTag(release.tag_name)) {
      return release.tag_name;
    }
  }
  return null;
}

/**
 * Build the exact success body shared by GET and POST.
 *
 * A release known to GitHub becomes `{"ok":true,"latest":"<tag>"}`; the
 * plain `{"ok":true}` body covers the no-release and GitHub-unavailable
 * cases so the firmware still treats the reading upload as successful.
 *
 * @param {*} latest the latest release tag, when one is known
 * @return {string}
 */
function successBody(latest) {
  if (!isReleaseTag(latest)) {
    return '{"ok":true}';
  }
  return '{"ok":true,"latest":"' + latest + '"}';
}

/**
 * Whether a value is a plain object: not null, not an array.
 *
 * @param {*} value
 * @return {boolean}
 */
function isPlainObject(value) {
  return value !== null && typeof value === 'object' && !Array.isArray(value);
}

/**
 * Coerce one reading to a number, or reject it.
 *
 * A numeric string is accepted because JSON producers disagree about quoting
 * a decimal, and the sheet needs a number for its `0.0` format to apply.
 *
 * @param {*} value
 * @param {string} where
 * @return {number}
 */
function readingValue(value, where) {
  let number = value;
  if (typeof value === 'string') {
    if (value.trim() === '') {
      reject(`${where}: value must not be empty`);
    }
    number = Number(value);
  } else if (typeof value !== 'number') {
    reject(`${where}: value must be a number, got ${typeof value}`);
  }
  if (!Number.isFinite(number)) {
    reject(`${where}: value must be a finite number`);
  }
  return number;
}

/**
 * Validate one `{name, value}` pair and return it in that shape.
 *
 * @param {*} pair
 * @param {string} where
 * @return {{name: string, value: number}}
 */
function parsePair(pair, where) {
  if (!isPlainObject(pair)) {
    reject(`${where}: each reading must be an object`);
  }
  const fields = Object.keys(pair).sort();
  if (fields.length !== 2 || fields[0] !== 'name' || fields[1] !== 'value') {
    reject(`${where}: each reading must have exactly "name" and "value"`);
  }
  if (typeof pair.name !== 'string') {
    reject(`${where}: name must be a string`);
  }
  const name = pair.name.trim();
  if (name === '') {
    reject(`${where}: name must not be empty or whitespace`);
  }
  if (name === TIMESTAMP_KEY) {
    reject(`${where}: "${TIMESTAMP_KEY}" is reserved for column A`);
  }
  return {name: name, value: readingValue(pair.value, `${where} "${name}"`)};
}

/**
 * Validate one sample and return it with its timestamp and readings.
 *
 * @param {*} sample
 * @param {number} index zero-based position in the batch
 * @return {{timestamp: number, sensors: Array<{name: string,
 *     value: number}>}}
 */
function parseSample(sample, index) {
  const where = `sample ${index + 1}`;
  if (!isPlainObject(sample)) {
    reject(`${where}: must be an object`);
  }
  if (!Number.isSafeInteger(sample.timestamp)) {
    reject(`${where}: timestamp must be an integer number of seconds`);
  }
  const sensors = [];
  if (sample.sensors !== undefined) {
    if (!Array.isArray(sample.sensors)) {
      reject(`${where}: sensors must be an array`);
    }
    const seen = new Set();
    for (const pair of sample.sensors) {
      const reading = parsePair(pair, where);
      if (seen.has(reading.name)) {
        reject(`${where}: "${reading.name}" appears more than once`);
      }
      seen.add(reading.name);
      sensors.push(reading);
    }
  }
  return {timestamp: sample.timestamp, sensors: sensors};
}

/**
 * Validate a POST body. Every sample is checked before anything is written,
 * so a rejected body never leaves a partial batch in the sheet.
 *
 * @param {string} text the raw request body
 * @return {{samples: Array<{timestamp: number,
 *     sensors: Array<{name: string, value: number}>}>}}
 */
function parsePayload(text) {
  if (typeof text !== 'string' || text.trim() === '') {
    reject('body is empty');
  }
  let body;
  try {
    body = JSON.parse(text);
  } catch (error) {
    reject(`body is not JSON: ${error.message}`);
  }
  if (!isPlainObject(body)) {
    reject('body must be a JSON object');
  }
  if (!Array.isArray(body.samples)) {
    reject('body must have a "samples" array');
  }
  if (body.samples.length === 0) {
    reject('"samples" must not be empty');
  }
  return {samples: body.samples.map(parseSample)};
}

/**
 * The header row to write against: the ones the sheet already has, or the
 * bootstrap row for an empty sheet.
 *
 * @param {Array<string>} headers the sheet's header row, contiguous
 * @return {Array<string>}
 */
function normalizeHeaders(headers) {
  if (!Array.isArray(headers)) {
    reject('headers must be an array');
  }
  const result = [];
  for (const header of headers) {
    if (typeof header !== 'string' || header.trim() === '') {
      reject('the header row must be a contiguous list of names');
    }
    result.push(header);
  }
  if (result.length === 0) {
    return [TIMESTAMP_KEY, CHIP_KEY];
  }
  if (result[0] !== TIMESTAMP_KEY) {
    reject(`column A must be headed "${TIMESTAMP_KEY}"`);
  }
  if (new Set(result).size !== result.length) {
    reject('the header row must not repeat a name');
  }
  return result;
}

/**
 * Decide what one batch writes.
 *
 * @param {Array<string>} headers the sheet's header row, empty for a new sheet
 * @param {Set<number>} existingTimestamps epoch seconds already in column A
 * @param {Array<{timestamp: number,
 *     sensors: Array<{name: string, value: number}>}>} samples a validated
 *     batch
 * @return {{headers: Array<string>, skipped: number,
 *     rows: Array<{timestamp: number, values: Object<string, number>}>}}
 *     `headers` is the full row after any appends, `rows` is newest first,
 *     and `skipped` counts duplicate timestamps that were dropped.
 */
function planWrite(headers, existingTimestamps, samples) {
  const plan = planColumns(headers, existingTimestamps, samples);
  return {
    headers: plan.headers,
    skipped: plan.skipped,
    rows: plan.rows,
  };
}

/**
 * Split `planWrite` so the column walk and the row filtering stay readable.
 *
 * @param {Array<string>} headers
 * @param {Set<number>} existingTimestamps
 * @param {Array<{timestamp: number,
 *     sensors: Array<{name: string, value: number}>}>} samples
 * @return {{headers: Array<string>, skipped: number,
 *     rows: Array<{timestamp: number, values: Object<string, number>}>}}
 */
function planColumns(headers, existingTimestamps, samples) {
  const planned = normalizeHeaders(headers);
  const known = new Set(planned);
  for (const sample of samples) {
    for (const reading of sample.sensors) {
      if (!known.has(reading.name)) {
        known.add(reading.name);
        planned.push(reading.name);
      }
    }
  }

  if (!(existingTimestamps instanceof Set)) {
    reject('existing timestamps must be a Set');
  }
  const candidates = [];
  // Seeded with the sheet's timestamps, so a replayed batch is skipped just
  // like a timestamp repeated inside the batch itself.
  const seen = new Set(existingTimestamps);
  let skipped = 0;
  for (const sample of samples) {
    if (seen.has(sample.timestamp)) {
      skipped += 1;
      continue;
    }
    seen.add(sample.timestamp);
    candidates.push(sample);
  }
  // `sort` is stable in V8, so equal timestamps keep the order they arrived
  // in; the duplicates above have already been removed.
  candidates.sort((left, right) => right.timestamp - left.timestamp);

  const rows = candidates.map(function(sample) {
    const values = {};
    for (const reading of sample.sensors) {
      values[reading.name] = reading.value;
    }
    return {timestamp: sample.timestamp, values: values};
  });
  return {headers: planned, skipped: skipped, rows: rows};
}

/**
 * The filled cells a plan writes, in column order, one array per row.
 *
 * A reading the sample did not carry becomes `''`, so the cell is left blank
 * rather than the row stopping short. Column A becomes an epoch millisecond
 * number for the date-time write.
 *
 * @param {{headers: Array<string>,
 *     rows: Array<{timestamp: number, values: Object<string, number>}>}} plan
 * @return {Array<Array<*>>}
 */
function planCells(plan) {
  return plan.rows.map(function(row) {
    return plan.headers.map(function(header) {
      if (header === TIMESTAMP_KEY) {
        return row.timestamp * 1000;
      }
      return Object.prototype.hasOwnProperty.call(row.values, header)
        ? row.values[header]
        : '';
    });
  });
}

if (typeof module !== 'undefined') {
  module.exports = {
    CHIP_KEY: CHIP_KEY,
    RELEASE_REPOSITORY: RELEASE_REPOSITORY,
    TARGET_SHEET_NAME: TARGET_SHEET_NAME,
    TIME_FORMAT: TIME_FORMAT,
    TIMESTAMP_KEY: TIMESTAMP_KEY,
    VALUE_FORMAT: VALUE_FORMAT,
    isReleaseTag: isReleaseTag,
    isTargetSheetName: isTargetSheetName,
    parsePayload: parsePayload,
    planCells: planCells,
    planWrite: planWrite,
    selectLatestRelease: selectLatestRelease,
    successBody: successBody,
  };
}
