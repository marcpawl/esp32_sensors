# Sensor name mapping in NVS

**Goal.** Persist each DS18B20 ROM-ID → friendly-name mapping in NVS and let the
user edit the names on the Configure page, with the ROM ID as the default name.
Sensor discovery is out of scope for this plan.

**Core decision.** Store all mappings in one `sensor_names` NVS blob, address
each form row as `sensor_name_<ROMID>`, normalize an empty or space-only name to
the uppercase 16-hex ROM ID, and reject duplicate names case-insensitively.

All paths are relative to the repository root. The checkout is in WSL at
`/home/marcpawl/github/esp32_sensors` on branch `sensor_html`.

## Background

- The scaffold already exists:
  - `components/logic/liblogic/include/logic/configuration_data.hpp` defines
    `kSensorNameMaxLength` (32), `SensorName`,
    `SensorNameMapping` (`device_id_`, `sensor_name_`), `SensorNameMappings`
    (capacity `espidfcpp::kMaxDs18b20Devices`, currently 3), and
    `ConfigurationData::sensor_name_mappings_`.
  - `components/logic/liblogic/src/configuration_data.cpp` has three
    `TODO(AI!)` sites: read, partial write, and full write.
  - `components/logic/liblogic/src/web/configuration_page.cpp` has an empty
    `append_sensor_name_mappings_section` and a `TODO(AI)`.
- `espidfcpp::OnewireDeviceId` is `std::array<std::byte, 8>` in on-wire order:
  family byte first, CRC last. `components/espidfcpp/libespidfcpp/include/espidfcpp/ds18b20.hpp`.
- The config page posts through
  `components/logic/liblogic/src/web/configuration_submission.cpp`, which
  currently rejects every unknown field name as `kMalformed`. The plan must
  extend it; persistence and rendering alone cannot save a name.
- `ConfigurationField` currently has 8 values and
  `configuration_submission.cpp` stores duplicate-field presence in a
  `std::uint8_t` bitmask. Bucket 1 first replaces it with
  `std::bitset<kConfigurationFieldCount>`, so the later ninth value needs no
  mask-width change and the width follows the enum count automatically.
- The page's changed-field JavaScript already compares every named input's
  `value` with its `defaultValue` and posts only changed fields. New sensor
  name inputs need no JavaScript change.
- `doc/Specification.md` §5.2 currently names a per-ROM key `map_<ROMID>`.
  An NVS key is limited to 15 characters and `map_` plus 16 hex characters is
  20, so that key cannot exist. This plan replaces it with one blob key.
- `doc/Specification.md` §5.1.3 also shows a Current Temp column. That column
  is deliberately omitted here: `ConfigurationData` has no temperature data
  and the TODO only asks for the read-only ROM ID and editable name.
- Discovery is not implemented anywhere yet. This plan makes
  `write_configuration_data()` persist whatever mappings are already in
  `ConfigurationData`; the later discovery feature can populate that vector.

## Storage format

Key: `sensor_names` (12 characters, within the 15-character NVS limit).

Value: one blob with this exact layout:

```
byte 0:            count, 0..kMaxDs18b20Devices (currently 3)
for each entry:
  bytes 0..7:      ROM ID, on-wire order (family first, CRC last)
  byte 8:          name length, 0..32
  bytes 9..8+L:    name bytes
```

Maximum size: `1 + 3 * (8 + 1 + 32) = 124` bytes.

- Serialization must use an explicit byte layout, not a raw struct memory
  dump: `SensorNameMapping` has padding and `static_string` has a size field.
- Names are normalized on write and on read: trim ASCII spaces, then replace a
  blank result with `format_device_id(id)`.
- A missing key means no mappings. A structurally invalid blob (bad count,
  truncated entry, trailing bytes, duplicate ROM IDs) logs a warning and reads
  as no mappings, so corrupt NVS cannot crash the config page.
- `write_configuration_fields()` writes the blob only when the field list
  contains the new pseudo-field `ConfigurationField::kSensorNames`; an
  unrelated partial save leaves the blob untouched.

## Form contract

- The renderer emits one row per mapping. The input's `name` and `id` are
  `sensor_name_` followed by the uppercase 16-hex ROM ID, for example
  `sensor_name_28FF64A1B21603C4`.
- The parser accepts upper- or lowercase hex in the suffix, but requires
  exactly 16 hex characters and an ID present in the current mappings.
- A posted value is trimmed of ASCII spaces. If the trimmed value is empty,
  the name becomes the uppercase ROM ID.
- The trimmed value must contain only printable ASCII (`0x20`..`0x7E`) and be
  at most 32 bytes. HTML and JSON escaping still apply because printable ASCII
  includes `&`, `<`, `>`, `"`, and `'`.
- Friendly names must be unique, compared case-insensitively after trimming
  and after replacing a blank name with its ROM ID. Duplicate names reject the
  save.
- An unknown ROM ID in a field name, a repeated field for the same ROM ID, and
  a direct post of the pseudo-field name `sensor_names` are all `kMalformed`.
- The Current Temp column is not rendered.

## Buckets

Implementation follows `.opencode/skills/plan_execution/SKILL.md`: work one
bucket at a time, tick it off, record deviations, commit, and stop for review.

- [x] **Bucket 1 — Replace the duplicate-field mask with `std::bitset`.**
  In `components/logic/liblogic/src/web/configuration_submission.cpp`:
  - Add `#include <bitset>`.
  - Replace `std::uint8_t seen = 0;` with
    `std::bitset<kConfigurationFieldCount> seen;`.
  - Replace the manual `bit`, `(seen & bit)`, and `(seen | bit)` logic with:
    ```cpp
    if (seen[index]) {
        result.status = SubmissionStatus::kMalformed;
        return result;
    }
    seen[index] = true;
    ```
    Use `operator[]` rather than `.test()` / `.set()`: the index is already
    bounded by the enum and exceptions are disabled.
  - Do not change the enum or any other file in this bucket.

  **Done when:** the existing
  `components/logic/tests/liblogictestcases/test/web/test_configuration_submission.cpp`
  suite passes unchanged. This is a pure refactor; duplicate-field behavior is
  identical.

- [x] **Bucket 2 — ROM ID text helpers and name normalization.**
  In `components/logic/liblogic/include/logic/configuration_data.hpp`:
  - Add `#include <optional>` and `#include <string_view>`.
  - Add
    `inline constexpr std::size_t kOnewireDeviceIdHexLength = 16;`
    and
    `using OnewireDeviceIdText = utility::static_string<kOnewireDeviceIdHexLength>;`.
  - Declare:
    - `OnewireDeviceIdText format_device_id(espidfcpp::OnewireDeviceId const&) noexcept`
      — uppercase hex, on-wire order, exactly 16 characters.
    - `std::optional<espidfcpp::OnewireDeviceId> parse_device_id(std::string_view) noexcept`
      — exactly 16 hex characters, upper or lower case; `std::nullopt`
      otherwise.
    - `std::string_view trim_ascii_spaces(std::string_view) noexcept` — removes
      leading and trailing `0x20` only.
    - `SensorName effective_sensor_name(SensorNameMapping const&) noexcept` —
      trims `sensor_name_`; if the result is empty, returns
      `format_device_id(device_id_)`.
    - `SensorName normalize_sensor_name(espidfcpp::OnewireDeviceId const&,
      std::string_view value) noexcept` — trims `value`; if empty, returns the
      ROM ID text; precondition: trimmed length is at most
      `kSensorNameMaxLength`.

  Implement them in `components/logic/liblogic/src/configuration_data.cpp`.
  Use a local `hex_value(char)` returning `-1` for a non-hex character.

  Tests in `components/logic/tests/liblogictestcases/test_configuration_data.cpp`:
  - format an ID containing bytes `00`, `0x0A`, `0x28`, `0xFF`, etc., and
    assert the exact uppercase string;
  - parse that string back and compare with `TEST_ASSERT_EQUAL_MEMORY`;
  - parse lowercase, too-short, too-long, and non-hex strings as `nullopt`;
  - `effective_sensor_name` maps an empty and an all-space name to the ROM ID
    and trims surrounding spaces from a non-empty name.

  **Done when:** the new helper cases pass in the host suite and no other file
  changes yet.

- [x] **Bucket 3 — Blob codec, the `kSensorNames` field, and NVS persistence.**
  In `components/logic/liblogic/include/logic/configuration_data.hpp`:
  - Add `kSensorNames` at the end of `ConfigurationField` (after
    `kDestination`) and set `kConfigurationFieldCount = 9`.
  - Keep `ConfigurationFields` and the error vector capacity keyed to that
    count; they grow to 9 automatically.

  In `components/logic/liblogic/include/logic/web/configuration_page.hpp`:
  - Append `"sensor_names"` to `detail::kFieldNames` so
    `form_field_name(kSensorNames)` and `configuration_field_from_name()`
    round-trip. This name is a marker, not a rendered input; the parser rejects
    a direct post of it in Bucket 4.

  In `components/logic/liblogic/src/web/configuration_submission.cpp`:
  - The duplicate-field mask is already a `std::bitset` from Bucket 1, so the
    ninth enum value needs no mask change.
  - Add `case ConfigurationField::kSensorNames:` to both `apply_text()` and
    `apply_value()`. In this bucket it is a no-op; Bucket 4 turns it into a
    `kMalformed` rejection.

  In `components/logic/liblogic/src/configuration_data.cpp`:
  - Add key `constexpr char kSensorNames[] = "sensor_names";`.
  - Add
    `constexpr std::size_t kMaxSensorNamesBlobBytes = 1 + espidfcpp::kMaxDs18b20Devices * (8 + 1 + kSensorNameMaxLength);`
    and `using SensorNamesBlob = utility::static_vector<std::byte, kMaxSensorNamesBlobBytes>;`.
  - Add `serialize_mappings(SensorNameMappings const&) -> SensorNamesBlob`
    using the layout above. For each mapping write the 8 ID bytes, then the
    length and bytes of `effective_sensor_name(mapping)`.
  - Add `deserialize_mappings(SensorNamesBlob const&) -> SensorNameMappings`.
    Validate count, record bounds, name length, duplicate ROM IDs, and no
    trailing bytes. On any failure, `ESP_LOGW(kTag, ...)` and return an empty
    `SensorNameMappings`. Normalize every successfully read name with
    `effective_sensor_name`.
  - Replace the read TODO with:
    ```cpp
    if (const auto blob = nvs.read_opt<SensorNamesBlob>(kSensorNames)) {
        data.sensor_name_mappings_ = deserialize_mappings(*blob);
    }
    ```
  - Replace the partial-write TODO by adding
    `case ConfigurationField::kSensorNames:` to the switch:
    ```cpp
    nvs.write(kSensorNames, serialize_mappings(data.sensor_name_mappings_));
    ```
  - Remove the full-write TODO. `write_configuration_data()` already loops
    over `kConfigurationFieldCount`, so it now includes `kSensorNames` and
    writes the blob through `write_configuration_fields()`.

  Tests in `test_configuration_data.cpp`:
  - write/read round trip for two mappings, including names at 32 bytes;
  - empty name written to NVS reads back as the ROM ID;
  - `"  outside  "` reads back as `"outside"`;
  - writing three mappings fills the vector and round-trips;
  - a missing `sensor_names` key yields an empty vector;
  - seed malformed blobs directly with `Nvs` (count above 3, truncated record,
    trailing bytes, duplicate ROM ID) and assert the reader returns empty;
  - a maximum-capacity blob (3 mappings, 32-byte names) round-trips.

  **Done when:** the host `test_configuration_data` cases pass, and the existing
  page/submission tests still compile and pass with the ninth enum value.

- [x] **Bucket 4 — Submission parsing for sensor name fields.**
  In `components/logic/liblogic/include/logic/web/configuration_page.hpp`:
  - Add
    `inline constexpr std::string_view kSensorNameFieldPrefix = "sensor_name_";`.

  In `components/logic/liblogic/src/web/configuration_submission.cpp`:
  - Before `configuration_field_from_name()`, test
    `name.starts_with(configuration_page::kSensorNameFieldPrefix)`.
  - For a sensor field:
    - parse the suffix with `parse_device_id()`; failure is `kMalformed`;
    - find the matching `sensor_name_mappings_` entry in
      `result.candidate`; not found is `kMalformed`;
    - keep a separate
      `std::bitset<espidfcpp::kMaxDs18b20Devices> seen_sensor_fields` indexed
      by the mapping's position, so posting the same ROM ID twice is
      `kMalformed`; set and test it with `operator[]` for the same reason as
      `seen`;
    - trim the posted value with `trim_ascii_spaces()`;
    - if the trimmed value is longer than `kSensorNameMaxLength`, add an error
      for `ConfigurationField::kSensorNames` with `kSensorNameMessage` and
      leave the current name unchanged;
    - otherwise assign `normalize_sensor_name(id, trimmed)`;
    - push `ConfigurationField::kSensorNames` into `changed_fields` only once,
      even when several sensor rows are posted.
  - Reject `*parsed == ConfigurationField::kSensorNames` as `kMalformed`; that
    marker must never be posted directly.
  - The existing normal-field path stays unchanged and still marks only the
    eight real fields in `seen`.

  Tests in `components/logic/tests/liblogictestcases/test/web/test_configuration_submission.cpp`:
  - posting `sensor_name_<ID>` updates the matching mapping and marks
    `kSensorNames` changed;
  - posting empty normalizes to the ROM ID;
  - posting spaces around a name trims them;
  - posting several sensor fields marks `kSensorNames` once;
  - unknown ROM ID, repeated field for the same ROM ID, and direct
    `sensor_names` are `kMalformed`;
  - a 33-character name is `kInvalid`, reports `kSensorNames`, and keeps the
    old name;
  - a control/non-ASCII character is `kInvalid`;
  - two mappings posted with the same name, including differing only by case,
    are `kInvalid`.

  **Done when:** the host `test_configuration_submission` cases pass.

- [x] **Bucket 5 — Validation rules for names.**
  In `components/logic/liblogic/include/logic/configuration_validation.hpp`:
  - Add `kSensorNameDuplicateMessage = "Sensor names must be unique"`;
    `kSensorNameMessage` already exists from Bucket 4.
  - In `detail`, add constexpr helpers:
    - `printable_ascii(std::string_view)` — every byte is `0x20`..`0x7E`;
    - `ascii_lower(char)`;
    - `equals_ignore_ascii_case(std::string_view, std::string_view)`.
  - In `validate_configuration()`, iterate `data.sensor_name_mappings_`:
    - compute `effective_sensor_name(mapping)` (empty/space-only becomes the
      ROM ID, so it is never empty and is always within 32 bytes);
    - reject a name containing a byte outside `0x20`..`0x7E` with
      `kSensorNames` / `kSensorNameMessage`;
    - compare each name with every earlier name case-insensitively; a match
      adds `kSensorNames` / `kSensorNameDuplicateMessage`.
  - `add_error` already keeps one message per field, so the section shows the
    first sensor-name problem.

  Tests in `components/logic/tests/liblogictestcases/test_configuration_validation.cpp`:
  - empty and all-space names are valid (they normalize to the ROM ID);
  - printable ASCII with internal spaces is valid;
  - a control byte and a byte above `0x7E` are invalid;
  - a name at 32 printable characters is valid;
  - exact and case-insensitive duplicates are invalid, including duplicates
    that only match after trimming.

  Also add the two submission cases deferred from Bucket 4 to
  `components/logic/tests/liblogictestcases/test/web/test_configuration_submission.cpp`:
  - a posted control/non-ASCII name is `kInvalid`;
  - two mappings posted with the same name, including differing only by case,
    are `kInvalid`.

  **Done when:** the host `test_configuration_validation` cases pass.

- [x] **Bucket 6 — Render the sensor name table.**
  In `components/logic/liblogic/src/web/configuration_page.cpp`:
  - Implement `append_sensor_name_mappings_section()`:
    - emit a `<fieldset>` with `<legend>Temperature sensors</legend>`;
    - when the mappings are empty, emit a short
      `<p>No sensors have been discovered yet.</p>` and the section error;
    - otherwise emit a table with `<thead><tr><th>ROM ID</th><th>Name</th></tr></thead>`;
    - each row has a read-only `<code>` cell containing
      `format_device_id(mapping.device_id_)`, and a name input with
      `id`/`name` equal to `kSensorNameFieldPrefix` plus that same uppercase
      hex text, `type="text"`, `maxlength="32"`, and
      `value="` + `effective_sensor_name(mapping)` + `"`;
    - HTML-escape both the ROM ID text (not strictly necessary, but keeps the
      helper contract) and the name with `append_escaped`;
    - append `append_field_error(out, errors, ConfigurationField::kSensorNames)`
      after the table or empty-state paragraph.
  - Add the minimum CSS needed for the table, for example
    `table{width:100%;border-collapse:collapse}` and
    `th,td{text-align:left;padding:.3rem 0}`. Keep the page under
    `kPageCapacity`.
  - Do not change the script: its changed-field loop already includes the new
    inputs.

  Tests in `components/logic/tests/liblogictestcases/test/web/test_configuration_page.cpp`:
  - a mapping renders the uppercase ROM ID and an input named
    `sensor_name_<ROMID>` with the friendly name as its value;
  - a mapping with an empty name renders the ROM ID as the value;
  - a name containing `&`, `<`, `>`, `"`, and `'` is HTML-escaped;
  - an empty mapping vector renders the empty-state paragraph;
  - a `kSensorNames` error renders the message;
  - three mappings with 32-byte names still leave `page.size() < page.capacity()`.

  **Done when:** the host `test_configuration_page` cases pass.

- [x] **Bucket 7 — Update the specification.**
  In `doc/Specification.md`:
  - §5.2: replace the `map_<ROMID>` row with `sensor_names` (blob) and describe
    the format: count, then 8-byte ROM ID + length-prefixed name per entry.
  - §5.2: note that the key holds all mappings, not one key per device.
  - §5.1.3: state that the ROM ID is the uppercase 16-hex on-wire ID; the
    friendly name defaults to the ROM ID; names are 1-32 printable ASCII
    characters, unique case-insensitively; the Current Temp column is not
    persisted or rendered by this feature.

  **Done when:** the specification no longer claims a per-ROM NVS key or a
  rendered temperature column for this feature.

- [x] **Bucket 8 — Quality gates.**
  Follow `.opencode/skills/quality_checks/SKILL.md`. From the repository root,
  run in order and fix what each reports:
  1. `./scripts/dev.py pycodestyle`
  2. `./scripts/dev.py format`
  3. `./scripts/dev.py format-check`
  4. `./scripts/dev.py build`
  5. `./scripts/dev.py build --analyzer`
  6. `./scripts/dev.py clang-tidy`
  7. `./scripts/dev.py test-linux`

  `self-check` is host-only and is not required because `scripts/dev.py` is not
  changed; run it if the execution environment makes it cheap.

  **Done when:** every gate prints its success line and exits zero.

## Deviations

- **Bucket 1 — pre-existing formatting drift left for Bucket 8.** Running
  `./scripts/dev.py format` also rewrote three files this bucket does not
  touch (`test_ds18b20.cpp`, `configuration_data.hpp`, and
  `configuration_page.cpp`), so they were already unformatted on the base
  commit. Those changes were reverted to keep this commit a pure refactor;
  Bucket 8's `format` gate will pick them up. `clang-tidy` also refused to run
  until `scripts/dev.py build components/espidfcpp/tests/wifi_ap_death` created
  that project's `compile_commands.json`; after that build it passed.

- **Bucket 2 — two helper cases beyond the listed tests.** The bucket's test
  list named formatting, parsing, and `effective_sensor_name` only. Cases for
  `trim_ascii_spaces` and `normalize_sensor_name` were added because this
  bucket is where both are implemented, so a later bucket will not add them
  retroactively. `format` also fixed the pre-existing include order and long
  alias line in `configuration_data.hpp`; that file is part of this bucket, so
  the fixes were kept.

- **Bucket 3 — `Nvs::read_opt` blob bug fixed.** The first read of any blob
  aborted with `ESP_ERR_NVS_INVALID_LENGTH`: `detail::read_blob` passed an
  uninitialized `read_length` to the second `nvs_get_blob` call, which treats
  the length as in/out and needs the buffer size on input. It is now
  initialized to the reported length. `test_nvs.cpp` always had blob read
  cases, but the host binary aborts inside `test_configuration_data` before
  they run, so none had executed; a case reading a blob seeded through the raw
  NVS API was added afterwards as a direct regression test.

- **Bucket 3 — `kSensorNames` shares the non-text switch branch.** clang-tidy's
  `bugprone-branch-clone` rejected a separate empty branch for `kSensorNames`
  in `apply_text`, so it is grouped with the channel/visibility cases there.
  It remains a no-op until Bucket 4 rejects a direct post of the marker.

- **Bucket 3 — ROM ID constant changed upstream.** While this bucket was in
  progress, commit `5bed37b` redefined `kOnewireDeviceIdHexLength` as
  `2 * max_size<OnewireDeviceId>()` and reformatted three files. That commit
  was kept as-is; the bucket only builds on it.

- **Bucket 4 — `kSensorNameMessage` moved into this bucket.** The parser's
  oversized-name error needs the message, but the bucket plan introduced it in
  Bucket 5. It is now defined with the other messages; Bucket 5 only adds the
  duplicate-name message.

- **Bucket 4 — two test cases deferred to Bucket 5.** “A control/non-ASCII
  character is invalid” and “two mappings with the same name are invalid”
  depend on the printable-ASCII and duplicate checks that Bucket 5 adds to
  `validate_configuration()`; neither can pass one bucket early. Both remain
  listed under Bucket 5's own validation tests. Two extra parser cases were
  added here: a lower-case ROM ID suffix is accepted, and a 32-character name
  is accepted (the maximum).

- **Bucket 5 — one extra validation case.** “Distinct sensor names are valid”
  was added to cover three mappings with different names, including one that
  starts with another name, so the duplicate check is shown not to overmatch.

- **Bucket 6 — the table wraps its rows in `<tbody>`.** The plan named the
  `<thead>` and the per-mapping rows but not a row group; the rows are emitted
  inside `<tbody>`/`</tbody>` so the markup is a valid table. No test or
  contract depends on the extra element.

- **Bucket 8 — analyzer false positive fixed in a pre-existing test line.**
  `build --analyzer` reported `-Wanalyzer-use-of-uninitialized-value` (CWE-457)
  from `std::string{"value=\""} + kDefaultDestination + '"'` in
  `test_configuration_page.cpp`. It is the same locationless GCC false positive
  that `liblogictestcases/CMakeLists.txt` already suppresses for
  `mcgowan/src/config_page.cpp`. Instead of a second per-file suppression, the
  expected destination value is now built with two `+=` steps, which avoids the
  `operator+` path the analyzer misreports; the assertion is unchanged.

- **Bucket 8 — Bucket 1's deferred formatting drift was already gone.**
  `./scripts/dev.py format` reported 187 files and changed none, so the three
  files Bucket 1 left unformatted had been fixed by later commits. The final
  gate results were pycodestyle, format-check, build (8 subprojects), analyzer
  (9 projects), clang-tidy (108 sources), and test-linux (3 suites), all `ok`.
