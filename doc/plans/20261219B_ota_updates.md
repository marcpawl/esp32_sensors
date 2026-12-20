Goal: Update the firmware over the air for field maintenance without plugging
the board into USB, checking for a newer GitHub Release as part of HTTP
requests the device already makes (the readings POST to the spreadsheet and
the config page's `/test` check), offering a manual update on the config page,
and allowing optional automatic updates after a successful readings POST.

Core decision: The Apps Script receiver queries GitHub Releases and includes
the latest stable tag in its existing `{"ok":true}` response body; the device
compares tags, refuses downgrades and pre-releases, and applies a newer
release from GitHub with TLS verification into a dual-OTA partition scheme
with rollback on failed boot, triggered either from the config page's Update
button or automatically after a successful readings POST when the option is
enabled.

## Buckets

Implementation follows `.opencode/skills/plan_execution/SKILL.md`. Stop for
review after each bucket.

- [x] 1. Firmware version identity and release comparison
  - Add a pure version module in `liblogic`, e.g.
    `include/logic/firmware_version.hpp` and `src/firmware_version.cpp`.
    - Define the release tag format `v<major>.<minor>-<YYYYMMDD>` (allow an
      optional third numeric component, e.g. `v1.2.3-20261219`).
    - Provide a parsed tag type, `parse_release_tag(std::string_view)`
      returning `std::optional`, and a comparison
      `is_newer_release(current_tag, candidate_tag)` that is true only when
      the candidate parses, the current parses, and the candidate is strictly
      newer by numeric version prefix then date. Equal, older, downgrade, and
      unparseable tags are never newer.
    - Expose the running firmware version as a string built from the current
      git branch and the UTC build date, e.g. `v0.1-20261219`. Compute it in
      `liblogic/CMakeLists.txt` with `execute_process` for the branch and
      `string(TIMESTAMP ... "%Y%m%d" UTC)` and pass it as a compile
      definition (with a safe fallback such as `v0.0-19700101` when not
      available in host tests or detached checkouts). Do not use a
      hand-edited version constant.
  - Register `test_firmware_version.cpp` in
    `components/logic/tests/liblogictestcases/CMakeLists.txt` with cases for
    parsing, ordering by prefix and date, equal tags, downgrades, malformed
    tags, and pre-release-looking tags (anything not matching the format is
    ignored).
  - Definition of done: `./scripts/dev.py test-linux` passes with the new
    cases, `./scripts/dev.py build` succeeds for the firmware, and the
    embedded version string is visible in the built firmware (e.g. in a
    host test using the compile definition).

- [ ] 2. Publish firmware releases from CI
  - Add a release workflow under `.github/workflows/` triggered on pushes
    to version branches (or `workflow_dispatch`), with
    `permissions: contents: write`. It pulls the pinned dev image, fetches
    submodules, builds `mcgowan` with `./scripts/dev.py build`, and derives
    the release tag from the branch name and UTC date using the same rule as
    bucket 1 (e.g. branch `v0.1` on 2026-12-19 -> `v0.1-20261219`).
  - Create a GitHub Release for that tag with the merged application image
    attached under the fixed asset name `mcgowan.bin`. If the release for the
    tag already exists, update/replace only that asset idempotently rather
    than creating duplicate releases. Do not mark releases as pre-releases
    from this workflow.
  - Confirm the workflow only ships a merged `mcgowan.bin` that the device
    can flash directly (no bootloader/partition table in the OTA asset).
  - Definition of done: the workflow file is valid YAML, the tag computation
    matches bucket 1, and a local build produces the asset the workflow will
    upload. Do not publish a real release from this task unless the user asks.

- [ ] 3. Apps Script receiver reports the latest stable release
  - In `spreadsheet/src/logic.js`, add pure helpers to select the latest
    release from GitHub API JSON and to build the success body:
    - ignore draft and pre-release entries and any tag that does not match
      the release-tag format;
    - select the newest remaining release (GitHub's release list is already
      newest-first; keep the selection rule pure and tested);
    - produce the exact success body `{"ok":true}` when no release is
      available and `{"ok":true,"latest":"<tag>"}` otherwise. Keep the body
      compact and deterministic.
  - In `spreadsheet/src/main.js`, query the GitHub releases API for
    `marcpawl/esp32_sensors` with `UrlFetchApp` (unauthenticated, bounded,
    handling non-200 and exceptions). Any GitHub failure or malformed
    response must fall back to `{"ok":true}` with no `latest` field, never
    fail a readings upload or GET. Both `doGet` and `doPost` return the same
    success body shape.
  - Add tests to `spreadsheet/test/logic.test.js` for selecting the latest
    stable tag, skipping pre-releases/drafts/malformed tags, empty lists, and
    the two body forms.
  - Update `doc/spreadsheet.md`: the success test is a 200 with an
    untruncated body starting from the `{"ok":true...}` contract, and the
    body may include the latest stable release tag; a GitHub failure still
    returns the plain success body.
  - Definition of done: `./scripts/dev.py test-spreadsheet` passes, `node
    --check` passes on the modified JS files, and the doc states the new
    contract.

- [ ] 4. Device parses the receiver response and decides on updates
  - Replace the exact-body success check in `logic/receiver_response.hpp`
    with a bounded parser producing a response struct such as
    `ReceiverResponse { bool ok; std::optional<ReleaseTag> latest; }`.
    Accept exactly a 200, untruncated body that is either `{"ok":true}` or
    `{"ok":true,"latest":"<valid-release-tag>"}`; any other body, invalid
    tag, truncated body, or extra fields is not success. Keep the current
    payload capacity and no-allocation style.
  - Expose a pure decision helper using bucket 1: an update is available
    only when the response has `ok` and a `latest` tag strictly newer than
    the running firmware version; never downgrade and ignore missing or
    invalid tags.
  - Update the connectivity-test destination probe and the readings upload
    path to use the new parser without changing their existing success
    semantics.
  - Update `test_receiver_response.cpp` (and any affected connectivity
    tests) for the plain body, a valid newer/older tag, malformed JSON,
    truncated bodies, and invalid tags.
  - Definition of done: `./scripts/dev.py test-linux` passes; plain
    `{"ok":true}` still succeeds on both GET probe and POST upload, and a
    response with `latest` preserves success while exposing the tag.

- [ ] 5. Dual-OTA partitions, rollback, and the OTA engine
  - First confirm the module's real flash capacity and image size. The
    current `sdkconfig.defaults` and Wokwi diagram assume 2 MB flash and the
    app binary is already close to 1 MB; two OTA slots plus bootloader,
    partition table, NVS, and otadata cannot fit the current image on 2 MB.
    Verify the hardware flash size. If it is genuinely 2 MB, stop and report
    the conflict in `## Deviations` for a user decision (larger flash or
    shrinking the app enough); do not silently produce an unbootable
    partition table.
  - Add a custom `mcgowan/partitions.csv` using `nvs`, `otadata`, `ota_0`,
    and `ota_1` (no factory partition), sized to the confirmed flash with
    equal OTA slots aligned as ESP-IDF requires. Select
    `CONFIG_PARTITION_TABLE_CUSTOM` and point
    `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME` at it in `sdkconfig.defaults`
    (and update the generated `sdkconfig` consistently). Enable
    `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` and the certificate bundle/TLS
    configuration needed to verify GitHub HTTPS endpoints.
  - Define a small OTA application interface in `liblogic` (injected
    downloader/flasher with a host-test fake) so the application logic stays
    host-testable. Implement the chip side behind `espidfcpp` using
    ESP-IDF OTA APIs over HTTPS with certificate-bundle verification:
    - download the release asset from
      `https://github.com/marcpawl/esp32_sensors/releases/download/<tag>/mcgowan.bin`;
    - validate the image through the ESP-IDF OTA APIs and write it to the
      inactive OTA slot;
    - only switch the boot slot after a complete, validated image;
    - on any download, TLS, validation, or write error, leave the running
      image as the boot target and report failure without rebooting;
    - on success, reboot.
  - Mark a freshly booted image valid at the normal main path (once
    `Application::initialize_state` succeeds and the mode dispatch proceeds)
    so a crash or panic before that point lets the bootloader roll back to
    the previous image on the next reset.
  - Add host tests for the logic-level update state/fake applier and failure
    paths. Confirm the firmware links and builds; the first flash of the new
    partition table/bootloader on existing boards is a one-time USB step
    (documented in bucket 8), since OTA cannot change the partition layout
    of an already-flashed single-app device.
  - Definition of done: `./scripts/dev.py build` succeeds, the partition
    table fits the confirmed flash, rollback is enabled in the firmware
    config, host tests pass, and the OTA HAL has a fake exercised by tests.

- [ ] 6. Automatic updates after a successful readings POST
  - Add a persisted configuration field `auto_update` (boolean, default
    off):
    - add it to `ConfigurationData`, NVS read/write, `ConfigurationField`,
      the config page form as a checkbox, submission parsing/validation, and
      the form's changed-field handling;
    - extend these tests for default-off and round-trip persistence and
      rendering:
      - `test_configuration_data.cpp`
      - `test_configuration_submission.cpp`
      - `test_configuration_page.cpp`
  - In Run mode, capture the `latest` tag from the successful readings POST
    response. When `auto_update` is enabled and the response reports a
    strictly newer release, run the OTA engine during the same wake cycle
    before powering sensors off and deep-sleeping:
    - success: reboot (the device then runs the new firmware and posts again
      in a short period, which is accepted);
    - failure: log the reason, keep the current firmware, continue the wake
      cycle to deep sleep, and retry on a later cycle (no tight loop, no
      extra check request).
  - Do not download or reboot when the option is off, when the response has
    no latest tag or an older/equal tag, or when the readings POST itself
    failed. Keep the existing retry/DHCP fallback behavior for readings
    uploads intact.
  - Add host tests with a fake OTA applier for the decision and ordering
    (auto off, newer tag, older/equal tag, failure, success/reboot).
  - Definition of done: `./scripts/dev.py test-linux` passes, the checkbox
    round-trips through the config page, and the run-mode path triggers OTA
    only on a successful POST with a newer release and the option enabled.

- [ ] 7. Config page version tag and manual update flow
  - Render the running firmware version tag (from bucket 1) visibly on the
    configuration page. Add an `Update firmware` button and a small status
    area; keep the existing form layout and accessibility conventions.
  - Include update availability in the `/test` result: the destination probe
    already GETs the Apps Script URL, so parse its response with bucket 4
    and add an additive JSON section to the `/test` snapshot, e.g.
    `{"latest":"v0.1-20261219","available":true}` (omit/null when no valid
    tag or not newer). Update
    `write_operational_json`, `OperationalData`, and the connectivity tests.
  - When `Update firmware` is clicked, run the check through the existing
    `/test` request/poll path using the form's station/ntp/destination
    values; once the test finishes, show the current and latest version and
    ask for confirmation before applying. If no newer release exists, show a
    message and do not change anything.
  - On confirmation, start the OTA apply path from Configure mode for the
    checked release (reusing the station connection path and OTA engine),
    returning a response before reboot. On success reboot; on failure leave
    the current firmware running and report the failure to the page. Do not
    show download progress. Prevent concurrent test/update runs the same way
    the connectivity test already guards its state.
  - Add/extend host tests for the version tag in rendered HTML, the `/test`
    JSON update fields, the update trigger handler, and the page script's
    confirm/check flow where testable.
  - Definition of done: `./scripts/dev.py test-linux` passes; the config page
    shows the version, the Update button checks via `/test`, asks before
    applying, and successfully triggers the OTA engine with a fake in tests.

- [ ] 8. Documentation and final verification
  - Update `doc/Specification.md` (and `doc/spreadsheet.md` where needed)
    for the firmware version tag, OTA behavior, the automatic-update option
    and default, manual config-page update, partition layout, rollback, TLS
    verification, the one-time USB reflash needed for the new partition
    table on existing boards, and the accepted extra posting after an update.
  - Run all applicable quality gates from the `quality_checks` skill through
    `./scripts/dev.py` for the changed C++, Python, JS, CMake, and Markdown
    files, and fix findings. Keep Markdown prose under 80 columns.
  - Verify the end-to-end path as far as available hardware and GitHub access
    allow: build, host suites, partition table contents/sizes, /test JSON,
    manual update, automatic update, and rollback. Record anything that
    could not be verified on target.
  - Definition of done: applicable quality gates pass and the verification
    results are summarized for review.

## Deviations
