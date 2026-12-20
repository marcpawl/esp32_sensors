/**
 * The web app entry points.
 *
 * GET proves the deployment is reachable and usable and reports the latest
 * stable firmware release. POST adds a batch and reports the same release.
 * Both return the same small success body, and both fail by throwing: Apps
 * Script cannot set an HTTP status code, so an uncaught error is the only way
 * to answer anything other than 200.
 *
 * The surrounding declarations live in `logic.js` (pure decisions) and
 * `sheet.js` (spreadsheet I/O); all three files share one global scope.
 */

/**
 * The latest stable firmware release tag, or null when GitHub cannot answer.
 *
 * The request is unauthenticated and bounded to one page of releases, newest
 * first. Any HTTP error, malformed JSON, or Apps Script fetch exception is
 * swallowed: a reading upload must still succeed when GitHub is unavailable.
 *
 * @return {?string}
 */
function latestRelease_() {
  try {
    const response = UrlFetchApp.fetch(
      'https://api.github.com/repos/' + RELEASE_REPOSITORY +
        '/releases?per_page=30',
      {
        method: 'get',
        headers: {
          Accept: 'application/vnd.github+json',
          'User-Agent': 'esp32-sensors-receiver',
        },
        muteHttpExceptions: true,
      });
    if (response.getResponseCode() !== 200) {
      return null;
    }
    return selectLatestRelease(JSON.parse(response.getContentText()));
  } catch (error) {
    return null;
  }
}

/**
 * The success body, shared by both methods.
 *
 * @param {?string} latest the latest stable release tag, when known
 * @return {TextOutput}
 */
function okResponse_(latest) {
  return ContentService.createTextOutput(successBody(latest))
      .setMimeType(ContentService.MimeType.JSON);
}

/**
 * Report that the sheet is reachable and usable.
 *
 * Read-only: it repeats POST's time-zone check without creating the target
 * sheet, so a misconfigured sheet fails the device's connectivity test instead
 * of looking healthy until the first upload.
 *
 * @return {TextOutput}
 */
function doGet() {
  const spreadsheet = SpreadsheetApp.getActiveSpreadsheet();
  assertUtc_(spreadsheet);
  return okResponse_(latestRelease_());
}

/**
 * Add a batch of samples.
 *
 * The lock wraps the read-then-write, because two simultaneous POSTs could
 * otherwise both conclude that a timestamp is new. It is released even when
 * validation throws, so a bad request cannot block the next one for 30 s.
 *
 * @param {Object} e the Apps Script event, carrying `postData.contents`
 * @return {TextOutput}
 */
function doPost(e) {
  const spreadsheet = SpreadsheetApp.getActiveSpreadsheet();
  assertUtc_(spreadsheet);

  const lock = LockService.getScriptLock();
  if (!lock.tryLock(30000)) {
    throw new Error('could not obtain the script lock within 30 seconds');
  }
  try {
    const body = e && e.postData ? e.postData.contents : '';
    const payload = parsePayload(body);
    // Resolve or create the target sheet inside the lock, so concurrent
    // first uploads cannot race to create it.
    const sheet = targetSheet_(spreadsheet);
    const headers = readHeaders_(sheet);
    const existing = readTimestamps_(sheet);
    const plan = planWrite(headers, existing, payload.samples);
    applyPlan_(sheet, headers, plan);
    return okResponse_(latestRelease_());
  } finally {
    lock.releaseLock();
  }
}
