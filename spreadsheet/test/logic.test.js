/**
 * Tests for the receiver's pure decisions.
 *
 * Run with `node --test` from `spreadsheet/`, or through
 * `./scripts/dev.py test-spreadsheet`, which runs the same command in the dev
 * container. Nothing here needs a sheet, a script project, or a login.
 */

const test = require('node:test');
const assert = require('node:assert/strict');

const {
  isReleaseTag,
  isTargetSheetName,
  parsePayload,
  planCells,
  planWrite,
  selectLatestRelease,
  successBody,
} = require('../src/logic.js');

/**
 * Build a POST body around the samples under test.
 *
 * @param {Array<Object>} samples
 * @return {string}
 */
function body(samples) {
  return JSON.stringify({samples: samples});
}

/**
 * One sample carrying the given readings, in order.
 *
 * @param {number} timestamp epoch seconds
 * @param {Array<{name: string, value: *}>} sensors
 * @return {{timestamp: number, sensors: Array<Object>}}
 */
function sample(timestamp, sensors) {
  return {timestamp: timestamp, sensors: sensors};
}

test('accepts a valid batch and keeps the pair order', function() {
  const parsed = parsePayload(body([
    sample(1765065600, [
      {name: 'chip', value: '121.3'},
      {name: 'outside', value: 12.4},
    ]),
    sample(1765058400, [
      {name: 'chip', value: '121.4'},
    ]),
  ]));
  assert.equal(parsed.samples.length, 2);
  assert.deepEqual(parsed.samples[0].sensors, [
    {name: 'chip', value: 121.3},
    {name: 'outside', value: 12.4},
  ]);
  assert.equal(parsed.samples[1].timestamp, 1765058400);
});

test('a sample without sensors is allowed', function() {
  const parsed = parsePayload(body([{timestamp: 1765065600}]));
  assert.deepEqual(parsed.samples[0], {
    timestamp: 1765065600,
    sensors: [],
  });
});

test('numeric strings become numbers', function() {
  const parsed = parsePayload(body([
    sample(1, [
      {name: 'a', value: '12.4'},
      {name: 'b', value: 3},
    ]),
  ]));
  assert.deepEqual(parsed.samples[0].sensors, [
    {name: 'a', value: 12.4},
    {name: 'b', value: 3},
  ]);
});

test('rejects an empty body', function() {
  assert.throws(() => parsePayload(''), /body is empty/);
  assert.throws(() => parsePayload('   '), /body is empty/);
  assert.throws(() => parsePayload(undefined), /body is empty/);
});

test('rejects malformed JSON', function() {
  assert.throws(() => parsePayload('{'), /body is not JSON/);
});

test('rejects a body that is not an object', function() {
  assert.throws(() => parsePayload('[]'), /body must be a JSON object/);
  assert.throws(() => parsePayload('null'), /body must be a JSON object/);
});

test('rejects a missing, malformed, or empty samples list', function() {
  assert.throws(() => parsePayload('{}'), /"samples" array/);
  assert.throws(() => parsePayload('{"samples":{}}'), /"samples" array/);
  assert.throws(() => parsePayload('{"samples":[]}'), /must not be empty/);
});

test('rejects a sample that is not an object', function() {
  assert.throws(() => parsePayload(body([5])), /sample 1: must be an object/);
});

test('rejects a bad timestamp', function() {
  assert.throws(() => parsePayload(body([{}])),
                /timestamp must be an integer/);
  assert.throws(
    () => parsePayload(body([{timestamp: '1765065600'}])),
    /timestamp must be an integer/,
  );
  assert.throws(
    () => parsePayload(body([{timestamp: 1.5}])),
    /timestamp must be an integer/,
  );
  assert.throws(
    () => parsePayload(body([{timestamp: 2 ** 53}])),
    /timestamp must be an integer/,
  );
});

test('rejects sensors that are not an array', function() {
  assert.throws(
    () => parsePayload(body([{timestamp: 1, sensors: {}}])),
    /sensors must be an array/,
  );
});

test('rejects a pair with the wrong fields', function() {
  const fields = /exactly "name" and "value"/;
  assert.throws(
    () => parsePayload(body([sample(1, [{name: 'chip'}])])),
    fields,
  );
  assert.throws(
    () => parsePayload(
      body([sample(1, [{name: 'chip', value: 1, unit: 'C'}])]),
    ),
    fields,
  );
  assert.throws(
    () => parsePayload(body([sample(1, ['chip'])])),
    /each reading must be an object/,
  );
});

test('rejects an empty, whitespace, or reserved name', function() {
  assert.throws(
    () => parsePayload(body([sample(1, [{name: '', value: 1}])])),
    /name must not be empty/,
  );
  assert.throws(
    () => parsePayload(body([sample(1, [{name: '  ', value: 1}])])),
    /name must not be empty/,
  );
  assert.throws(
    () => parsePayload(body([sample(1, [{name: 5, value: 1}])])),
    /name must be a string/,
  );
  assert.throws(
    () => parsePayload(body([sample(1, [{name: 'timestamp', value: 1}])])),
    /reserved for column A/,
  );
});

test('rejects the same name twice in one sample', function() {
  assert.throws(
    () => parsePayload(body([sample(1, [
      {name: 'chip', value: 1},
      {name: 'chip', value: 2},
    ])])),
    /"chip" appears more than once/,
  );
});

test('accepts the same name in different samples', function() {
  const parsed = parsePayload(body([
    sample(1, [{name: 'chip', value: 1}]),
    sample(2, [{name: 'chip', value: 2}]),
  ]));
  assert.equal(parsed.samples.length, 2);
});

test('rejects a value that is not numeric', function() {
  assert.throws(
    () => parsePayload(body([sample(1, [{name: 'a', value: ''}])])),
    /value must not be empty/,
  );
  assert.throws(
    () => parsePayload(body([sample(1, [{name: 'a', value: 'warm'}])])),
    /value must be a finite number/,
  );
  assert.throws(
    () => parsePayload(body([sample(1, [{name: 'a', value: null}])])),
    /value must be a number/,
  );
  assert.throws(
    () => parsePayload(body([sample(1, [{name: 'a', value: true}])])),
    /value must be a number/,
  );
});

test('sheet matching is case-insensitive and exact', function() {
  assert.equal(isTargetSheetName('readings'), true);
  assert.equal(isTargetSheetName('Readings'), true);
  assert.equal(isTargetSheetName('READINGS'), true);
  assert.equal(isTargetSheetName('Sheet1'), false);
  assert.equal(isTargetSheetName('readings2'), false);
  assert.equal(isTargetSheetName(' readings'), false);
  assert.equal(isTargetSheetName('readings '), false);
  assert.equal(isTargetSheetName(null), false);
});

test('an empty sheet bootstraps timestamp and chip', function() {
  const plan = planWrite([], new Set(), parsePayload(body([
    sample(1765065600, [{name: 'outside', value: 1}]),
  ])).samples);
  assert.deepEqual(plan.headers, ['timestamp', 'chip', 'outside']);
  assert.equal(plan.rows.length, 1);
  assert.deepEqual(plan.rows[0].values, {outside: 1});
});

test('a new name is appended after the last filled header', function() {
  const plan = planWrite(
    ['timestamp', 'chip', 'outside'],
    new Set(),
    parsePayload(body([
      sample(1, [
        {name: 'greenhouse', value: 1},
        {name: 'water_tank', value: 2},
      ]),
    ])).samples,
  );
  assert.deepEqual(
    plan.headers,
    ['timestamp', 'chip', 'outside', 'greenhouse', 'water_tank'],
  );
});

test('names are ordered by first appearance across the batch', function() {
  const plan = planWrite(
    ['timestamp', 'chip'],
    new Set(),
    parsePayload(body([
      sample(3, [{name: 'b', value: 1}, {name: 'a', value: 2}]),
      sample(2, [{name: 'a', value: 3}, {name: 'c', value: 4}]),
    ])).samples,
  );
  assert.deepEqual(plan.headers, ['timestamp', 'chip', 'b', 'a', 'c']);
});

test('rows come out newest first however the batch arrived', function() {
  const plan = planWrite(
    ['timestamp', 'chip'],
    new Set(),
    parsePayload(body([
      sample(100, [{name: 'chip', value: 1}]),
      sample(300, [{name: 'chip', value: 3}]),
      sample(200, [{name: 'chip', value: 2}]),
    ])).samples,
  );
  assert.deepEqual(
    plan.rows.map((row) => row.timestamp),
    [300, 200, 100],
  );
});

test('a timestamp already in the sheet is skipped', function() {
  const plan = planWrite(
    ['timestamp', 'chip'],
    new Set([200]),
    parsePayload(body([
      sample(200, [{name: 'chip', value: 2}]),
      sample(100, [{name: 'chip', value: 1}]),
    ])).samples,
  );
  assert.equal(plan.skipped, 1);
  assert.deepEqual(plan.rows.map((row) => row.timestamp), [100]);
});

test('a timestamp repeated inside the batch is skipped', function() {
  const plan = planWrite(
    ['timestamp', 'chip'],
    new Set(),
    parsePayload(body([
      sample(200, [{name: 'chip', value: 1}]),
      sample(200, [{name: 'chip', value: 2}]),
      sample(100, [{name: 'chip', value: 3}]),
    ])).samples,
  );
  assert.equal(plan.skipped, 1);
  assert.deepEqual(plan.rows.map((row) => row.values.chip), [1, 3]);
});

test('a name the sample omits leaves a blank cell', function() {
  const plan = planWrite(
    ['timestamp', 'chip', 'outside'],
    new Set(),
    parsePayload(body([
      sample(200, [{name: 'chip', value: 1}]),
      sample(100, [{name: 'outside', value: 2}]),
    ])).samples,
  );
  assert.deepEqual(planCells(plan), [
    [200000, 1, ''],
    [100000, '', 2],
  ]);
});

test('planCells writes column A as epoch milliseconds', function() {
  const plan = planWrite(
    ['timestamp', 'chip'],
    new Set(),
    parsePayload(body([sample(1765065600, [{name: 'chip', value: 1}])]))
      .samples,
  );
  assert.deepEqual(planCells(plan), [[1765065600000, 1]]);
});

test('rejects a header row that does not start with timestamp', function() {
  assert.throws(
    () => planWrite(['time', 'chip'], new Set(), []),
    /column A must be headed "timestamp"/,
  );
});

test('accepts release tags in the branch-and-date form', function() {
  assert.equal(isReleaseTag('v0.1-20261220'), true);
  assert.equal(isReleaseTag('v1.2.3-20261219'), true);
  assert.equal(isReleaseTag('v4294967295.1-20261219'), true);
});

test('rejects malformed release tags', function() {
  assert.equal(isReleaseTag('0.1-20261220'), false);
  assert.equal(isReleaseTag('v0.1'), false);
  assert.equal(isReleaseTag('v0.1-2026122'), false);
  assert.equal(isReleaseTag('v0.1-202612200'), false);
  assert.equal(isReleaseTag('v0.1-20261220-rc1'), false);
  assert.equal(isReleaseTag('v0.1-20261301'), false);
  assert.equal(isReleaseTag('v0.1-20261200'), false);
  assert.equal(isReleaseTag('v0.1-20261232'), false);
  assert.equal(isReleaseTag('v0.1-00000101'), false);
  assert.equal(isReleaseTag('v4294967296.1-20261219'), false);
  assert.equal(isReleaseTag('v0.1.2.3-20261219'), false);
  assert.equal(isReleaseTag(null), false);
  assert.equal(isReleaseTag(undefined), false);
});

test('selects the newest stable release from the GitHub list', function() {
  const releases = [
    {tag_name: 'v0.1-20261220', draft: true, prerelease: false},
    {tag_name: 'v0.1-20261219', draft: false, prerelease: true},
    {tag_name: 'not-a-tag', draft: false, prerelease: false},
    {tag_name: 'v0.1-20261218', draft: false, prerelease: false},
    {tag_name: 'v0.1-20261217', draft: false, prerelease: false},
  ];
  assert.equal(selectLatestRelease(releases), 'v0.1-20261218');
});

test('returns null when no stable release is available', function() {
  assert.equal(selectLatestRelease(null), null);
  assert.equal(selectLatestRelease({}), null);
  assert.equal(selectLatestRelease([]), null);
  assert.equal(selectLatestRelease([null, 'v0.1-20261220']), null);
  assert.equal(selectLatestRelease([
    {tag_name: 'v0.1-20261220', draft: true},
    {tag_name: 'v0.1-20261219', prerelease: true},
  ]), null);
});

test('builds the success body with or without a release', function() {
  assert.equal(successBody('v0.1-20261220'),
               '{"ok":true,"latest":"v0.1-20261220"}');
  assert.equal(successBody(null), '{"ok":true}');
  assert.equal(successBody(undefined), '{"ok":true}');
  assert.equal(successBody('not-a-tag'), '{"ok":true}');
});

test('rejects a header row with a blank or repeated name', function() {
  assert.throws(
    () => planWrite(['timestamp', ''], new Set(), []),
    /contiguous list of names/,
  );
  assert.throws(
    () => planWrite(['timestamp', 'chip', 'chip'], new Set(), []),
    /must not repeat a name/,
  );
});
