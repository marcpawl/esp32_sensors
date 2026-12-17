# NTP sync every 23 hours

## Goal and core decision

**Goal:** Cut wake time/power by syncing NTP only when more than 23 hours
have passed since the last successful sync. The last successful sync epoch is
stored in the retained `RtcData` block (`RTC_DATA_ATTR` on firmware,
`VolatileRtcDataStore` in the simulator), and is also settable and observable
through the simulator console JSON as `rtc_ntp_time` (an optional, independent
key; `0` = never synced). A missing/zero timestamp, a clock earlier than the
stored value, or a gap over a named 23-hour constant makes a sync due; only
success updates it; failures keep it and preserve the current retry/DHCP/reboot
behaviour; skipped NTP still connects WiFi and POSTs measurements. `donny.py`
preserves and displays `rtc_ntp_time` across restarts.

**Core decision:** Persist the last successful NTP epoch in the retained RTC
data and compare it with `system_clock::now()`, exposing that value through the
simulator's JSON protocol so the skip path can be demonstrated and tested.

## Buckets

Follow `.opencode/skills/plan_execution/SKILL.md` to implement these buckets
one at a time.

- [x] **Bucket 1 — Retained NTP time and schedule helper**

  - Replace the `std::optional<RtcData>` AP-cache state in
    `components/logic/liblogic/include/logic/rtc_data.hpp` with a
    three-state `std::variant`, and add the timestamp as a `RtcData` member:
    - nested `RtcData::NotStored`, `RtcData::NotValid`, and
      `RtcData::Valid { Bssid bssid; std::uint8_t channel; }`;
    - `using ApCache = std::variant<NotStored, NotValid, Valid>;`
    - `ApCache ap{};` (first alternative = not stored on cold boot);
    - `std::uint32_t ntp_time = 0;` (last successful NTP sync, epoch
      seconds; `0` = never synced).
  - Change `RtcDataStore` to `RtcData load() const noexcept` and
    `void store(RtcData const&) noexcept` — no `std::optional` wrapper.
    `RtcData` itself carries the not-stored/not-valid/valid state, while
    `ntp_time` stays independent of the AP state. The firmware block
    (`mcgowan/src/rtc_storage.cpp`) and `VolatileRtcDataStore` retain the
    whole struct with no separate globals. Keep the
    `static_assert(std::is_trivially_copyable_v<RtcData>)` check; if the
    standard library's `variant` fails it, stop and report rather than
    weakening the retained-memory requirement.
  - Update every consumer that treated a non-empty optional as a valid AP
    cache:
    - `Application::make_station_config()` and the cache flag passed to
      `ConnectionPolicy` in `run_state()` use
      `std::get_if<RtcData::Valid>(&data.ap)`;
    - `learned_ap_update()` returns `RtcData`, sets `ap` to
      `RtcData::Valid`, and preserves the existing `ntp_time`;
    - simulator `console_apply.cpp` and `console_render.cpp` map the
      `rtc_valid` JSON key to `Valid`/`NotValid` and preserve `ntp_time`
      when the AP cache is cleared;
    - a cleared cache is `NotValid`, not `NotStored`; `NotStored` is the
      cold-boot default.
  - Extend `test_rtc_data.cpp` for the default `NotStored` state, and
    `test_connection_policy.cpp` for a learned AP preserving `ntp_time`.
  - Add `logic/ntp_schedule.hpp` and `logic/ntp_schedule.cpp` under
    `components/logic/liblogic/`:
    - `inline constexpr std::chrono::seconds kMinNtpInterval{23 * 60 * 60};`
    - `bool ntp_sync_due(std::uint32_t last_sync_epoch,
      std::int64_t now_epoch) noexcept`, true when `last_sync_epoch == 0`,
      when `now_epoch < last_sync_epoch` (clock reset/behind), or when
      `now_epoch - last_sync_epoch > kMinNtpInterval.count()`. Exactly
      23 hours is **not** due.
    - Add the `.cpp` to `SRCS` in `liblogic/CMakeLists.txt`.
  - Add `components/logic/tests/liblogictestcases/test_ntp_schedule.cpp`
    covering: never synced (0), clock behind stored, equal time, one second
    before/at 23 hours (not due), one second past 23 hours (due), and a large
    `now_epoch` beyond `uint32_t` range. List it in the test CMakeLists.
  - Extend `test_volatile_rtc_data_store.cpp` for the NTP time round-trip,
    the default `NotStored` state, and storing `ntp_time` without altering
    the `ap` alternative.
  - Done when `./scripts/dev.py test-linux
    components/logic/tests/liblogictestcases` and
    `components/simulator/tests/libsimulatortestcases` pass, and the new
    headers compile on both targets.

- [x] **Bucket 2 — Apply the interval in Run mode**

  - In `components/logic/liblogic/src/application.cpp`, load the retained
    record once, take `last_sync = record.ntp_time`, compute `now_epoch` from
    `std::chrono::system_clock::now()` (seconds since epoch, as
    `std::int64_t`), and compare with `ntp_sync_due`.
  - In `Application::run_state()`, call `update_system_time()` and its
    existing static-to-DHCP retry/reboot handling only when a sync is due.
    When skipped, log at info level with the stored time and carry on to
    measurement/POST and deep sleep as before.
  - In `update_system_time()`, keep the existing failure logging and
    `SystemTimeResult::FAIL`, but on success take the epoch returned by
    `NtpClient::sync`, load the retained `RtcData`, set `ntp_time`, and
    `store()` it before returning `SUCCESS`. This must preserve the `ap`
    variant. Failures never write the timestamp.
  - Include `logic/ntp_schedule.hpp` in `application.cpp`; update the header
    comment on `update_system_time()` in `application.hpp` if needed.
  - Done when the firmware and linux builds compile with warnings as errors,
    the logic and simulator test suites pass, and the skip/due paths are
    visible from the guard in `run_state()`.

- [x] **Bucket 3 — Simulator console JSON `rtc_ntp_time`**

  - In `components/simulator/libsimulator/src/console_protocol_detail.hpp`:
    add `ntp_time_presence` and `ntp_time` (`std::uint32_t`) to `RtcFields`;
    document that `rtc_ntp_time` is independent of the all-or-nothing
    `rtc_bssid`/`rtc_channel`/`rtc_valid` group.
  - In `console_parse.cpp`:
    - Parse the optional `rtc_ntp_time` key as an unsigned 32-bit decimal
      integer (`0`..`4294967295`), setting `rtc.presence` and
      `rtc.ntp_time_presence` only when it parses.
    - Keep the existing all-or-nothing check on `rtc_bssid`,
      `rtc_channel`, and `rtc_valid` untouched so a line with only
      `rtc_ntp_time` is valid.
    - Add a distinct parse error for an invalid value (for example
      `kInvalidRtcNtpTime` with message "rtc_ntp_time must be an unsigned
      32-bit integer"), preserving malformed-JSON precedence.
  - In `console_apply.cpp`: load the current record once, set `ap` to
    `RtcData::Valid{bssid, channel}` or `RtcData::NotValid` when the existing
    all-or-nothing RTC group is present, apply `ntp_time` independently when
    `rtc.ntp_time_presence` is present, and `store()` the combined record
    once. Clearing the AP cache must keep `ntp_time`.
  - In `console_render.cpp`: render `"rtc_ntp_time":<uint32>` in every
    snapshot after `rtc_valid`, reading the loaded record's `ntp_time`;
    render `rtc_valid` true only when `ap` holds `RtcData::Valid`.
  - Update `components/simulator/tests/libsimulatortestcases/`:
    - Extend `test_console_protocol.cpp` expected snapshots with
      `rtc_ntp_time`, and add cases for setting `rtc_ntp_time` alone, a
      read/edit/write round trip, `0` and `4294967295`, and rejection of
      negative, float, string, and overflowing values.
    - Extend `test_volatile_rtc_data_store.cpp` for NTP time persistence and
      independence from the AP cache.
  - Done when the linux simulator test suite passes and the console protocol
    error/lock-step tests still pass.

- [x] **Bucket 4 — `scripts/donny.py`**

  - Add `"rtc_ntp_time"` after `"rtc_valid"` in the preferred key order of
    `render_model()`.
  - Add `"rtc_ntp_time"` after `"rtc_valid"` in the `_preserved_state()`
    tuple so the simulator restart restores it.
  - Update `scripts/test_donny.py` render-order and preserved-state cases for
    the new key.
  - Done when `./scripts/dev.py self-check` passes.

- [x] **Bucket 5 — Documentation**

  - Update `doc/Specification.md`:
    - In Run mode / sampling description, state that NTP runs only when more
      than 23 hours have passed since the last successful sync (or on first
      boot/clock reset), and that skipped NTP still connects WiFi and POSTs.
    - In the RTC memory table (§3.9), add the retained last-successful NTP
      epoch (`ntp_time`, 4 B, 0 = never synced) and note the AP cache is a
      not-stored/not-valid/valid state alongside it.
  - Keep the simulator field list in `console_protocol_detail.hpp` only; do
    not duplicate it in AGENTS docs.
  - Done when the Markdown follows the repository markdown rules and reads
    consistently with the implemented behaviour.

## Deviations

