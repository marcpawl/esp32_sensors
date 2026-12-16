# Static IP and cached AP for lower wake power

**Goal.** Cut Wi-Fi wake/connect time on mcgowan to extend battery life with
two opt-in controls on the existing config page — Static-IP enable and DHCP
enable — plus an auto-learned BSSID/channel cache that falls back to a full AP
scan and re-learns on success.

**Core decision.** The toggles and the static address fields live in the
existing NVS-backed configuration page and storage, not in Kconfig or a new
endpoint. The learned AP cache is an injected `RtcDataStore`: mcgowan injects
the `RTC_DATA_ATTR` implementation, donny injects an in-memory one whose
contents donny.py preserves in the model JSON and sends back on restart.
Static is tried first; DHCP is the fallback when its toggle is on; a
static-only failure fails the wake; both toggles off means no station,
alongside the existing empty-station-SSID rule.

## Background

- Issue `#294` proposes skipping NTP on most wakes and using a static IP plus
  a cached channel. Only the addressing/AP-cache part is in scope; NTP
  cadence is unchanged. Host tests, not hardware current measurements, are
  the agreed verification gate.
- Static addressing is deliberately IPv4-only: the form accepts an IPv4
  dotted-quad address, netmask, gateway, and DNS server. IPv6 address forms,
  prefix lengths, router-advertisement routing, and IPv6 DNS belong to a
  separate issue and are out of scope here.
- `ConfigurationData` in
  `components/logic/liblogic/include/logic/configuration_data.hpp` owns the
  persisted fields. `ConfigurationField` indexes the page, the form field
  name table, the submission parser, validation errors, and the NVS writer.
  NVS keys and defaults are in
  `components/logic/liblogic/src/configuration_data.cpp`.
- `configure_wifi()` in
  `components/logic/liblogic/src/wifi_configuration.cpp` starts the station
  only when the station SSID is non-empty. `Application::start_station()`
  in `components/logic/liblogic/src/application.cpp` calls
  `WifiRadio::start_station()` then `wait_until_station_ready()`.
- `espidfcpp::StationConfig` in
  `components/espidfcpp/libespidfcpp/include/espidfcpp/wifi_types.hpp`
  carries only SSID/password today. `WifiRadio` in
  `components/espidfcpp/libespidfcpp/include/espidfcpp/wifi.hpp` owns both
  netifs and the WiFi event handler.
- ESP-IDF's default `WIFI_EVENT_STA_CONNECTED` action starts DHCP only when
  the DHCP client status is `INIT`. If the client is stopped and a valid
  static `esp_netif_ip_info_t` is already set, it posts `IP_EVENT_STA_GOT_IP`
  without a DHCP exchange. Static IP must therefore be applied before the
  station connects, by stopping the client and calling
  `esp_netif_set_ip_info()`.
- `wifi_sta_config_t.sta.channel` is a scan *hint*: the driver scans that
  channel first and then the others. `bssid_set` with `bssid` restricts the
  target AP. `esp_wifi_sta_get_ap_info()` supplies the BSSID and channel to
  learn after a successful association.
- `RTC_DATA_ATTR` does not compile on `linux` and the deep-sleep API is
  unlinkable there, so the retained cache must live in firmware-only files
  under `mcgowan/src/`, as `components/logic/AGENTS.md` requires. `liblogic`
  owns only the value type and the store interface, so both `mcgowan` and
  `donny` can inject an implementation into `Application`.
- `Application` is constructed in exactly two places:
  `mcgowan/src/main.cpp` and
  `components/simulator/exe/donny/main/main.cpp`. `donny_hwsim` reuses the
  donny main sources, so it follows the same injection path.
- The donny console protocol in `components/simulator/libsimulator/src/`
  is a flat JSON object. `console_parse.cpp` builds `ParsedLine`,
  `console_apply.cpp` mutates `BoardSimulator`, and `console_render.cpp`
  writes the snapshot. `scripts/donny.py` reads each `MODEL <json>` line,
  and `_preserved_state()` selects fields to send when it restarts donny;
  `_spawn()` already sends that dictionary as the first console line.
- The router keeps DHCP enabled for other clients. The static address must
  be reserved for, or excluded from the pool for, the sensor; otherwise the
  device gets an address conflict. The config page must say this.

## Toggle matrix

The addressing choice is two independent booleans, evaluated in this order:

- Both off: no station, even when a station SSID is stored.
- Static on, DHCP on: try static first; on *any* connectivity failure fall
  back to DHCP for that wake and retry the failed step once.
- Static on, DHCP off: use static only; a failure fails the wake.
- Static off, DHCP on: use DHCP.
- Static off, DHCP off: no station, as above.

An empty station SSID still disables the station independently of the
toggles. The cached-AP fallback — one retry with `bssid_set = 0` and
`channel = 0`, then re-learning on success — applies in every mode except
"no station", including Static. An IP conflict or bad gateway is not fixed
by an AP rescan; the DHCP fallback handles it when enabled.

"Any connectivity failure" means an error from addressing setup, station
readiness, NTP sync, or measurement POST. `update_system_time()` currently
aborts on failure and must return a status so the policy can react. A POST
retry after DHCP fallback can duplicate a reading; this is accepted and
logged. Falling back may change the source IP of the sensor's data.

Defaults must preserve current behaviour: static off, DHCP on, no cached
AP. Existing configurations with no new NVS keys therefore keep using DHCP
and full scans.

## Buckets

Implementation follows `.opencode/skills/plan_execution/SKILL.md`.

**Stop gate.** Wait for plan review before starting Bucket 1. After review,
work the buckets in order and stop for review after each one.

- [x] **Bucket 1 — persist and validate the new configuration fields.**
  - Add to `ConfigurationData`: `static_ip_enabled_ = false`,
    `dhcp_enabled_ = true`, and four dotted-quad strings for static IP,
    gateway, netmask, and DNS. Use `espidfcpp::Ipv4AddressText` or an
    equivalent fixed-capacity text type.
  - Add six `ConfigurationField` values and raise
    `kConfigurationFieldCount` from 9 to 15. Add the matching form names:
    `static_enabled`, `dhcp_enabled`, `static_ip`, `static_gateway`,
    `static_netmask`, `static_dns`.
  - Add NVS keys, defaults, reads, and writes in
    `components/logic/liblogic/src/configuration_data.cpp`. Missing keys
    must yield the defaults above.
  - Extend `validate_configuration()` and the submission parser. A strict
    IPv4 dotted-quad parser accepts four decimal octets of 0–255 and
    rejects signs, spaces, empty octets, and leading zeros other than `0`.
    Do not add family auto-detection or IPv6 syntax here. Static fields
    are required only when `static_ip_enabled_` is true; stale values from
    a previous static setup must not block DHCP mode. Both toggles off is
    valid and means no station.
  - Render the two toggles and four text fields on the config page, with
    short help text saying the static address must be reserved or excluded
    from the router's DHCP pool. Keep HTML escaping of all values.
  - Add cases to `components/logic/tests/liblogictestcases/` for defaults,
    form round-trip, valid/invalid octets, conditional requirement of the
    static fields, and both-toggles-off validity.
  - **Done when:** `./scripts/dev.py test-linux unit-tests/unit-tests-linux`
    passes, no existing field name or NVS key changed, and a fresh NVS
    namespace reads as static off / DHCP on.

- [x] **Bucket 2 — radio support for cached AP and static addressing.**
  - Extend `espidfcpp::StationConfig` with a `CachedAp` value holding a
    six-byte BSSID, a channel, and a validity flag. Keep the existing
    SSID/password semantics and default to "no cached AP".
  - Add an addressing field to `StationConfig` carrying the mode and the
    four static addresses. Apply it in `WifiRadio::start_station()` and
    `reconfigure_station()` before the driver connects: for Static, call
    `esp_netif_dhcpc_stop()` then `esp_netif_set_ip_info()` and set DNS;
    for DHCP, leave or restart the DHCP client and do not set a static IP.
  - Add `WifiRadio::connected_ap_info()` returning the BSSID and channel
    from `esp_wifi_sta_get_ap_info()`, with a "not available" result when
    the station is not associated. Pass `bssid_set`, `bssid`, and
    `channel` to `esp_wifi_set_config()` when a cached AP is supplied.
  - Mirror the new driver calls in `hal_stub` and `hal_hwsim` so host tests
    can observe them, without changing the simulated connection timing.
  - Add cases in `components/espidfcpp/tests/libespidfcpptestcases/`:
    cached config reaches the driver, no cached config leaves a full scan,
    Static stops DHCP and sets the address, DHCP does neither, and AP info
    is read after a successful connect.
  - **Done when:** host tests assert all five behaviours and
    `./scripts/dev.py build mcgowan` passes for the ESP32-S3 target.

- [x] **Bucket 3 — RTC data API and injection into `Application`.**
  - Add `logic/rtc_data.hpp` in `liblogic`: a trivially copyable `RtcData`
    value with a six-byte BSSID, channel, and validity flag; an
    `RtcDataStore` interface with `load()` and `store()`; and a
    `VolatileRtcDataStore` implementation with a plain in-memory member.
    No `RTC_DATA_ATTR` or deep-sleep call in `liblogic`.
  - Change `Application` to take `RtcDataStore&` in addition to `Board&`,
    and use that reference instead of owning the cache. Keep the default
    `RtcData` invalid so existing behaviour is unchanged.
  - Create `mcgowan/src/rtc_storage.hpp` and `rtc_storage.cpp`: an
    `RTC_DATA_ATTR` `RtcData` block and a `liblogic` store implementation
    that reads and writes it. List both files in
    `mcgowan/main/CMakeLists.txt` and inject the store in
    `mcgowan/src/main.cpp`.
  - Give `BoardSimulator` a public `VolatileRtcDataStore` and pass it from
    `components/simulator/exe/donny/main/main.cpp` into `Application`.
    `donny_hwsim` reuses that main and needs no separate change. Do not
    write the volatile store to NVS or the flash image.
  - **Done when:** `mcgowan`, `donny`, and `donny_hwsim` build, no
    `RTC_DATA_ATTR` appears outside `mcgowan/src/`, and all host suites
    pass with both existing `Application` call sites updated.

- [x] **Bucket 4 — donny's JSON round-trip for the RTC contents.**
  - Add three flat fields to the console protocol: `rtc_bssid`,
    `rtc_channel`, and `rtc_valid`. Render them in every snapshot,
    including `error_with_state_document`, so donny.py always sees the
    current store. Use the same colon-separated uppercase hex BSSID text
    already used for sensor IDs.
  - Extend `ParsedLine` with an `RtcFields` value and parse the three keys
    in `console_parse.cpp`. Treat them as all-or-nothing: if any appears,
    all three must be present and well formed — BSSID of six octets,
    channel 0–13, boolean validity. Add `ParseError::kInvalidRtcData`.
  - In `console_apply.cpp`, write the parsed values through
    `BoardSimulator`'s store when all three are present; otherwise leave
    the store untouched. Keep the existing power-off reboot ordering.
  - In `scripts/donny.py`, add the three keys to `_preserved_state()` so a
    restart sends them back through `_spawn()`, and include them in
    `render_model()`'s preferred key order. Python treats the values as
    opaque and does no BSSID parsing.
  - Add cases in `components/simulator/tests/libsimulatortestcases/` for a
    read/edit/write round trip, partial-field rejection, invalid BSSID and
    channel rejection, and state included in an error document. Add cases
    in `scripts/test_donny.py` that assert `_preserved_state()` carries the
    three keys and that a restart's first sent document contains them.
  - **Done when:** a snapshot can be sent back unchanged with a byte-
    identical result, a fresh donny without the fields starts with an
    invalid store, and a donny.py restart restores the values even though
    donny itself never persists them.

- [x] **Bucket 5 — connection policy and fallback in `Application`.**
  - Add a pure policy in `liblogic` that turns the two toggles, the cached
    AP, and operation results into the ordered attempts from the matrix:
    cached AP, full-scan retry, then DHCP fallback when enabled. Make the
    policy's decisions testable without a radio.
  - Change `update_system_time()` to report failure instead of aborting,
    and let `try_post_measurements()` report the failure already available.
  - In `Application::start_station()` and `run_state()`, apply the policy:
    do not start the station when either the SSID is empty or both toggles
    are off; build `StationConfig` from the injected store's `load()`;
    on an AP-not-found failure retry with no cached AP and call `store()`
    with the newly learned AP info on success; on any Static failure with
    DHCP enabled, switch the station to DHCP and retry the failed step
    once; with DHCP disabled, fail the wake as today. Log every fallback
    and re-learn.
  - Keep one attempt per fallback stage; do not loop indefinitely. Keep
    the existing reboot-on-unrecoverable-failure behaviour.
  - Add cases for all five matrix rows, AP re-learn, no re-learn after a
    full scan that fails, and Static-to-DHCP retry after NTP or POST
    failure. Cover the duplicate-POST warning without changing the
    receiver contract.
  - **Done when:** the new policy cases pass on `linux`, the firmware
    still aborts/reboots only on unrecoverable failures, and no NTP
    cadence behaviour changed.

- [x] **Bucket 6 — verify and document the deployment requirement.**
  - Run `./scripts/dev.py qc` from the repository root and fix what it
    reports. Record in the issue or a closing comment that NTP cadence was
    deliberately left out and that verification is host tests only.
  - Confirm the config page help text states that a static address must be
    reserved or excluded from the router's DHCP pool, and that falling
    back to DHCP can change the sensor's source IP.
  - **Done when:** `qc` passes end to end and the documentation note is
    present.

## Deviations

- Bucket 2: the strict IPv4 parser moved into `espidfcpp/wifi_types.hpp`
  (with `logic::parse_ipv4_address` delegating) so the radio layer can
  validate static addresses without depending on `liblogic`.
- Bucket 2: `connected_ap_info()` returns `std::optional<CachedAp>`; the
  hwsim backend reports a fixed synthetic BSSID and the configured AP channel
  so a learned cache stays stable across simulator restarts, without changing
  its association timing.
- Bucket 3: `RtcData` has no `valid` flag; `RtcDataStore::load()` returns
  `std::optional<RtcData>` and `store()` takes `std::optional<RtcData> const&`,
  with an empty optional meaning an invalid cache. `VolatileRtcDataStore`
  lives in the simulator layer (`simulator/volatile_rtc_data_store.hpp`)
  rather than `liblogic`.
- Bucket 5: the both-toggles-off rule also gates Configure mode station starts
  and `configure_wifi()`, and `configure_wifi()` applies the persisted
  addressing, so every station start follows the same matrix. The AP-not-found
  check lives behind `WifiRadio::station_ap_not_found()`, which compares
  against ESP-IDF's `WIFI_REASON_NO_AP_FOUND`; `hal_stub` mirrors that macro so
  `liblogic` needs no `esp_wifi` dependency.
