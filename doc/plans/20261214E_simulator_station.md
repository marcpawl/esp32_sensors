# Simulator station: whole connectivity test green

**Goal.** On a developer host (WSL Ubuntu on this PC; Linux Mint also
supported), one host-side command puts the simulator in Configure mode at
`http://localhost:8080`, where typing the real router SSID/password plus a
runtime-supplied Sheets destination and pressing **Test connectivity**
turns all three stages green — the first step toward the simulator
posting samples to Google Sheets.

**Core decision.** Build the simulator's station on `mac80211_hwsim`
virtual radios in a new opt-in privileged compose service, started by
host-side `donny.py` — accepting that association is
virtual-radio-to-virtual-AP using the typed credentials (the password
is genuinely checked by `hostapd`), while all IP traffic (NTP,
destination GET/POST) is real egress from the container to the
internet.

## Background

- `donny` links the stub Wi-Fi driver:
  - `components/simulator/exe/donny/CMakeLists.txt` sets
    `COMPONENTS main hal_stub liblogic libsimulator`.
  - `hal_stub`'s `esp_wifi_connect()` returns `ESP_OK` but never
    delivers STA_CONNECTED/GOT_IP events, so the station stays
    `connecting` forever.
  - The connectivity test therefore times out:
    `ConnectivityTest::step_station()` in
    `components/logic/liblogic/include/logic/connectivity_test.hpp`
    waits up to `kStationReadyTimeoutMs` (15 s) for
    `station_snapshot().status == connected`.
  - `WifiRadio::station_snapshot()` marks the station connected only
    after an `IP_EVENT_STA_GOT_IP` event carrying a non-zero IP.
- Configure mode already has the right shape and needs no firmware
  change:
  - `Application::configure_state()` in
    `components/logic/liblogic/src/application.cpp` runs APSTA,
    serves HTTP on port 8080, and the test button calls
    `WifiRadio::reconfigure_station()` without dropping the AP.
  - The page's test runs three stages in order: station, NTP,
    destination. NTP is the `hal_stub` fake and succeeds at once.
    The destination stage GETs the entered URL via
    `espidfcpp::HttpClient::probe()` and requires the Sheets
    receiver's success body.
  - The built-in destination default is a placeholder URL, so the
    destination stage reports `not_configured` until a real URL is
    entered.
- The real-radio backend exists but is only used by a demo:
  - `components/simulator/exe/wifi_hwsim/` selects
    `THERMO_WIFI_BACKEND=HWSIM`, linking `hal_hwsim` instead of the
    stub driver, through `components/espidfcpp/libespidfcpp/`.
  - `hal_hwsim` (`components/hal/hal_hwsim/src/wifi_driver_hwsim.cpp`)
    maps AP to `wlan0`/`hostapd` and station to
    `wlan1`/`wpa_supplicant`, fixed interface names.
  - It never posts STA_CONNECTED/GOT_IP events, has no
    `esp_wifi_sta_get_ap_info`, and hardcodes the station's
    `scan_freq=2412` (channel 1 only).
  - Its netifs are placeholders; no IP traffic flows over the
    virtual radios. Traffic leaving the process uses the
    container's own network namespace.
- Docker today:
  - `scripts/donny.py` refuses to run outside the dev container
    (`in_container()` gate in `main()`) and spawns `donny.elf`
    directly with line-JSON pipes on stdin/stdout.
  - The `dev` service publishes `127.0.0.1:8080:8080`, but only the
    long-running container started by `./scripts/dev.py up` serves
    it; ephemeral `docker compose run` containers publish nothing.
  - The profiled `wifi` service
    (`docker/docker-compose.yml`, `docker/wifi-entrypoint.sh`) is
    root-started, drops to the work-tree owner with ambient
    `NET_ADMIN`/`NET_RAW`/`SYS_MODULE`, uses host networking, and
    mounts `/lib/modules`. It has never been tried on this host.
  - `./scripts/dev.py up` already runs
    `docker compose up -d dev` naming only the `dev` service.
- Defaults that matter:
  - Firmware AP default SSID `thermo`, password `thermo12`,
    channel 1, subnet 172.168.99.1/24
    (`components/espidfcpp/libespidfcpp/src/wifi.cpp`).
  - The browser never joins the firmware AP in the simulator; it
    reaches port 8080 through Docker publishing/host networking.
- Follow the repository skills while implementing: `cmake`,
  `cpp-coding-standards`, `cpp_qc`, `python_qc`, `markdown`, and
  `platform_layers` (layering rules for any new component/project).

## Constraints and non-goals

- The stub `donny` is unchanged: CI, `test-linux`, and CLion keep
  the deterministic driver. The HWSIM variant is opt-in only.
- The normal `dev` compose service is byte-identical after this
  work. Privilege stays behind a compose profile, never in `dev`,
  CI, or CLion helpers (`docker/AGENTS.md`).
- `./scripts/dev.py up` keeps starting only the `dev` service.
- No physical radio: no USB dongle, no host NIC takeover, no true
  association to the real router's radio. Association is between
  the two `mac80211_hwsim` radios.
- No firmware behaviour change: `liblogic` and `mcgowan` logic,
  including the 15 s station deadline, are untouched.
- RUN-mode sampling/posting to Google is a later plan. This plan
  ends at a green connectivity test from Configure mode.
- The real Sheets destination URL is typed at runtime and never
  committed, logged by the plan, or written into fixtures.
- Supported host for the HWSIM variant is Linux Mint (a
  real-Linux Docker host, where host networking is the init
  netns). WSL Ubuntu under Docker Desktop is unsupported for
  it: Bucket 1 proved the radios and port 8080 are unreachable
  from such containers. The stub `donny` keeps working
  everywhere as today.

## Buckets

Implementation follows `.opencode/skills/plan_execution/SKILL.md`.
Work the buckets in order, stopping for review after each.

- [x] **Bucket 1 — spike: prove the platform on this host.**
  - Run the existing demo unchanged, from the repo root:
    - `./scripts/dev.py build components/simulator/exe/wifi_hwsim`
    - `./scripts/dev.py wifi` running
      `components/simulator/exe/wifi_hwsim/build_linux/wifi_hwsim.elf`
    - `./scripts/dev.py wifi` running
      `python3 components/simulator/exe/wifi_hwsim/test.py`
  - Confirm or refute each assumption, and record the outcome in
    this plan's Deviations section before any other bucket starts:
    - `modprobe mac80211_hwsim radios=2` succeeds in the Docker
      Desktop VM kernel, and `wlan0`/`wlan1` appear and are free.
    - Networking: decide bridge-with-published-8080 versus host
      networking by testing which one lets the Windows/WSL browser
      reach a server on container port 8080, and lets the
      container configure the hwsim interfaces. A throwaway
      `docker compose run` override or a one-off server inside
      `dev.py wifi` is fine for the spike; do not commit it.
    - AP mechanism: decide between a second hostapd BSS on `wlan0`
      broadcasting the station SSID, and rewriting the AP SSID to
      the station SSID on station config. Pick whichever
      `mac80211_hwsim` actually supports with both radios busy.
    - Scanning: with the demo AP on a channel other than 1, time
      association with no `scan_freq` restriction. Note the
      seconds; Bucket 3 needs the total inside the deadline.
    - Egress: from the `wifi` container, DNS resolves and an HTTPS
      GET to `https://script.google.com/` completes.
  - If the module or networking cannot work under Docker Desktop,
    stop after this bucket and report the evidence; the fallback
    decision (for example Mint-only) is a review decision, not an
    implementer choice.
  - **Done when:** Deviations records a yes/no per assumption
    above, the networking mode, the AP mechanism, and the
    measured association time. No other file changes.

- [x] **Bucket 2 — `hal_hwsim` reports a connected station.**
  - In `components/hal/hal_hwsim/src/wifi_driver_hwsim.cpp`:
    - Post `WIFI_EVENT_STA_CONNECTED` then `IP_EVENT_STA_GOT_IP`
      when `esp_wifi_connect()` sees `wpa_state=COMPLETED`. Use
      the event forms `WifiRadio::handle_wifi_event()` already
      consumes, with the existing `post_wifi_event` helper
      extended for the IP payload.
    - GOT_IP address: a fixed documented address on the firmware
      AP subnet, 172.168.99.2, since no DHCP runs on the virtual
      radios. Never 0.0.0.0 — the wrapper ignores it.
    - On deliberate disconnect/stop, post
      `WIFI_EVENT_STA_DISCONNECTED` with
      `WIFI_REASON_ASSOC_LEAVE` so the wrapper keeps its
      connecting state during reconfigure.
    - Implement `esp_wifi_sta_get_ap_info()`: `ESP_OK` with an
      RSSI while the station is COMPLETED (from `wpa_cli` status
      if available, otherwise a documented synthetic value),
      `ESP_ERR_WIFI_NOT_CONNECT` otherwise, mirroring the stub.
  - Extend the `wifi_hwsim` demo main to wait for the station and
    log `station_snapshot()` (status, IP, RSSI) before exiting,
    keeping its AP-death mode semantics unchanged.
  - **Done when:** the Bucket 1 demo commands pass again, the
    demo log shows the station connected with IP 172.168.99.2,
    and `test.py` still exits 0 in normal mode and aborts in
    death mode.

- [x] **Bucket 3 — station credentials create their own AP.**
  - In `hal_hwsim`, when a station config is set, ensure hostapd
    broadcasts a BSS with exactly that SSID/password, using the
    mechanism Bucket 1 selected:
    - The BSS channel is the configured AP channel (default 1).
    - An empty station password means an open BSS, matching the
      supplicant's `key_mgmt=NONE` path.
    - If the mechanism replaces the AP SSID, document that
      simulator-only divergence in a code comment; if it adds a
      BSS, the firmware AP keeps its own SSID.
  - Remove the hardcoded `scan_freq=2412`; use the scanning
    approach and timing Bucket 1 measured. Keep the total
    `esp_wifi_connect()` wait inside the connectivity test's
    15 s station deadline with margin — reduce poll attempts if
    the measured scan needs it, rather than touching `liblogic`.
  - Change the `wifi_hwsim` demo's station SSID to a value
    different from its AP SSID (`thermo-hwsim-ap`), so the demo
    itself proves adoption.
  - Never log station passwords; configs stay in
    `/tmp/thermo-hwsim/` inside the ephemeral container as today.
  - **Done when:** the demo associates its station to the adopted
    BSS with a non-default AP channel configured, and a demo run
    with a deliberately wrong station password never reports
    connected.

- [x] **Bucket 4 — buildable HWSIM `donny` variant.**
  - Add `components/simulator/exe/donny_hwsim/` as a new ESP-IDF
    `linux` project mirroring `exe/donny/` and `exe/wifi_hwsim/`:
    - Set `THERMO_WIFI_BACKEND=HWSIM` before `project()`.
    - `COMPONENTS` is `main hal_stub hal_hwsim liblogic
      libsimulator`, plus whatever `main` already requires.
    - Reuse `exe/donny/main/` sources by relative path if ESP-IDF
      accepts them; otherwise copy `main.cpp`/`flash_image.*`
      and keep the copies identical. Either way, flash-image
      compile definitions point at this project's own build dir
      (`donny_hwsim_flash.bin` beside `donny_hwsim.elf`).
  - Register the project in the root `CMakeLists.txt` next to
    `donny`/`wifi_hwsim`, and update every enumeration a build or
    test failure surfaces in `scripts/dev.py`/`scripts/test_dev.py`
    (the project is built by the root build but, like
    `wifi_hwsim`, is not a `test-linux` suite).
  - Update `.opencode/skills/platform_layers/SKILL.md` with the
    new project's row, and `components/simulator/AGENTS.md` with
    the variant and its launch path.
  - The stub `donny` target and sources stay untouched.
  - **Done when:**
    `./scripts/dev.py build components/simulator/exe/donny_hwsim`
    passes, the root `./scripts/dev.py build` passes including
    stub `donny`, and `--analyzer` passes for the new project.

- [x] **Bucket 5 — compose service and host-side `donny.py`.**
  - `docker/docker-compose.yml`: add a profiled `donny-wifi`
    service (profile `donny-wifi`) following the `wifi` service:
    - Same pinned image and `pull_policy`, root start through
      `docker/wifi-entrypoint.sh`, ambient `NET_ADMIN`,
      `NET_RAW`, `SYS_MODULE`.
    - Mounts: project at `/project`, `/lib/modules` read-only,
      `/sys` read-only.
    - Networking and the 8080 mapping exactly as Bucket 1
      decided: published `127.0.0.1:8080:8080` for bridge, or
      host networking with its documented browser path.
    - `ASAN_OPTIONS`/`UBSAN_OPTIONS` as in the `wifi` service,
      a distinct hostname, and no sshd exposure.
  - The `dev` service definition does not change. Add or extend
    a `test_dev.py` case pinning that `dev.py up` still composes
    only `up -d dev`.
  - `scripts/donny.py` gains a host mode; in-container behaviour
    is unchanged:
    - `main()` no longer dies outside the container. Dispatch on
      `in_container()`: inside, spawn the ELF directly as today;
      outside, spawn the containerised HWSIM ELF.
    - Host mode spawns, with pipes and text mode as today:
      `docker compose -f docker/docker-compose.yml --profile donny-wifi run --rm -i donny-wifi bash -l -c "<path>/components/simulator/exe/donny_hwsim/build_linux/donny_hwsim.elf"`.
      Build this argv in a pure helper so host-runnable unit
      tests can pin it without Docker.
    - `DONNY_FLASH_FILE` is set to the container-side path
      (`/project/.../build_linux/donny_hwsim_flash.bin`); the
      bind mount makes it the same file host-side `--new-nvs`
      erases.
    - Restarts reuse the same spawn path. `close()` terminates
      the compose process and waits, so `--rm` removes the
      container and its daemons.
    - The ELF-missing error names
      `./scripts/dev.py build components/simulator/exe/donny_hwsim`.
    - The docstring documents both modes and that host mode is
      for a real-Linux Docker host (Linux Mint).
    - Host mode refuses to run under WSL (detect via the kernel
      release string or `WSL_DISTRO_NAME`) with a message naming
      the Docker Desktop netns limitation and pointing at Mint,
      instead of failing obscurely inside the container.
  - Extend `scripts/test_donny.py` for the argv helper, the
    in/out-of-container dispatch, and the flash env path.
  - Update `docker/AGENTS.md` and the `doc/Developer.md` Wi-Fi
    section: the new service, why it is profiled, and any
    host caveat Bucket 1 recorded.
  - **Done when:** pycodestyle and `self-check` pass,
    `docker compose config` validates from the host, the `dev`
    service diff is empty, and `./scripts/dev.py up` followed by
    `./scripts/dev.py down` behaves as before.

- [x] **Bucket 6 — end-to-end verification in Configure mode.**
  - On the Mint PC: build the variant (`./scripts/dev.py build
    components/simulator/exe/donny_hwsim`), then from a host
    terminal run `python3 scripts/donny.py`.
  - In the TUI send switch state power on, config on, run off
    (exact field spellings from the console protocol) and wait
    for the model snapshot.
  - Open `http://localhost:8080/` in the host browser; the config
    page loads.
  - Enter the real router SSID/password, leave the NTP host at
    its default, paste the real Sheets destination URL (runtime
    only), and choose **Test connectivity**: station, NTP, and
    destination all report success, with a station IP shown.
  - Repeat with a wrong station password: the station stage
    fails, the page keeps being served, then the correct
    password succeeds again.
  - Save the configuration from the page, restart the simulator
    from `donny.py`, and confirm Configure mode connects the
    station on boot with the saved credentials.
  - Quit `donny.py`: the container is removed, port 8080 is free
    again, and no `hostapd`/`wpa_supplicant` survives.
  - **Done when:** every step above is observed and the
    `donny.py` session log is pasted into the PR description.
    The destination URL itself never appears in the PR.

- [ ] **Bucket 7 — quality gates.**
  - Run the full gates and fix what they report:
    - `./scripts/dev.py qc`
    - `./scripts/dev.py build --analyzer`
    - `./scripts/dev.py wifi` running
      `components/simulator/exe/wifi_hwsim/test.py` (the privileged
      backend changed in Buckets 2–3)
  - Confirm CI-shaped commands still pass without the new
    profile: pull/build/`test-linux` via the normal `dev`
    service, which `qc` exercises.
  - **Done when:** all gates pass, and this plan is ready to
    move to `doc/plans/archive/` per the `plan_execution` skill.

## Deviations

### Bucket 1 — spike results (2026-12-14)

- Module and radios: **yes, with a race.** `mac80211_hwsim`
  loads in the shared WSL2 VM kernel (6.18.58.1-microsoft-standard-WSL2)
  and creates `wlan0`/`wlan1` in the init network namespace;
  they persist across containers until the VM restarts. On the
  very first load the radios took longer than `hal_hwsim`'s
  fixed 500 ms wait to appear (`ip link set wlan0 up` reported
  no such device), so Bucket 2 must poll for the interfaces
  instead of sleeping once.
- Networking: **containerised design refuted on this host.** A
  Docker Desktop host-networked container runs in a cloned
  dockerd netns, not the init netns, so the radios are invisible
  to its `ip`/`hostapd`/`wpa_supplicant` (sysfs still lists them;
  netlink does not). A server bound to port 18080 in that
  container was also unreachable from the WSL host loopback.
  Bridge networking would isolate the radios the same way. On
  Mint, dockerd runs in the init netns and host networking
  equals it, so the containerised form should work there; that
  remains untested.
- Egress: **yes.** HTTPS GETs to `https://script.google.com/`
  and `https://example.com/` returned 200 from the `wifi`
  container.
- AP mechanism: **additional BSS.** hostapd brought up
  `wlan0.1` as a second BSS on the same radio/channel, and the
  station associated to the second SSID. Bucket 3 uses this;
  the firmware AP keeps its own SSID.
- Scanning and association time: **about 4 s.** With no
  `scan_freq` restriction, association on channel 6 completed
  in roughly 4 s in both the single-BSS and multi-BSS manual
  runs — inside the 15 s station deadline with margin.
- Host-run path: **works.** From the WSL host (init netns) as
  root, manual `hostapd` + `wpa_supplicant` associated cleanly,
  and the spike daemons were stopped afterwards. The spike
  installed `hostapd`, `wpasupplicant`, and `iw` on this host
  (reversible with `apt remove`); no spike processes remain.
- Consequence: Buckets 2–4 are unaffected (the backend changes
  and the variant build do not depend on the netns question).
  Bucket 5's containerised launch cannot work under Docker
  Desktop, so Bucket 5 needs a redesign decision at review:
  run the HWSIM ELF directly on the host on both supported
  hosts (Docker stays build-only, privilege for the ELF child
  via sudo/setpriv ambient caps), versus containerised on
  Mint only with WSL unsupported. The core decision — virtual
  radios, real egress — is unchanged either way.

### Bucket 1 — decision: Mint only (2026-12-14)

- Resolved at review: containerised on Mint only (Bucket 5 as
  written, plus a WSL refusal in host mode). The host-run ELF
  alternative was considered and rejected for now: it needs
  host packages (`hostapd`, `wpasupplicant`, `iw`,
  `iproute2`, `kmod`), glibc at least 2.39 to run the
  container-built ELF, a sudo/setpriv privilege path, and a
  guard against the backend's hardcoded `wlan0`/`wlan1` names
  colliding with Mint's physical Wi-Fi. The containerised form
  needs none of that where dockerd runs in the init netns.
- Work transfers to the Mint PC at this checkpoint: continue
  with Bucket 2 there. Buckets 6–7 verification also happens
  on Mint; the WSL host packages installed by the spike can
  be removed with `apt remove hostapd wpasupplicant iw`.

### Bucket 1 — spike repeated on Mint (2026-12-15)

Host is Linux Mint 22.3 on kernel 7.0.0-44-generic. The
containerised form refuted under Docker Desktop works here:

- Module and radios: **yes.** `modprobe mac80211_hwsim
  radios=2` inside the `wifi` container exited 0 and
  `wlan0`/`wlan1` appeared free, the physical NIC being
  `wlp0s20f3`. After `rmmod`, the unchanged demo ELF passed
  cold (`radio up` with AP and station active), so the WSL
  500 ms race did not reproduce in this single cold run;
  Bucket 2 should still poll for the interfaces.
- Networking: **host networking.** The container's netns
  (`net:[4026531833]`) is the host's, and a throwaway HTTP
  server on port 18080 in the `wifi` container answered
  200 to a host `curl` and showed in host `ss`. Port 8080
  was held during the spike by the long-running `dev`
  publish, with nothing serving behind it: Bucket 5 must
  not bind 8080 host-networked while `dev.py up` runs.
- Egress: **yes.** DNS resolves `script.google.com` from
  the `wifi` container, and an HTTPS GET completes (302,
  or 200 when following redirects).
- AP mechanism: **SSID rewrite.** An additional BSS is
  refuted on this kernel with hostapd 2.10. Foreground
  hostapd logs show `BSS count 2` and `START_AP` for both
  `wlan0` and `wlan0.1`, then a kernel `STOP_AP` for
  `wlan0.1` about 75 ms later; `wlan0.1` reverts to
  `managed`, no beacon for it is scannable, and the
  supplicant stays `SCANNING` beyond 60 s. The same
  happens with a pre-created `__ap` `wlan0.1` and two
  hostapd instances. The wiphy advertises up to 2048
  AP/managed interfaces and the kernel logs no reason.
  Bucket 3 therefore takes its SSID-rewrite branch on
  Mint, with the documented simulator-only divergence.
- Scanning and association: **9.7 s.** Single-BSS on
  channel 6 with no `scan_freq`, from supplicant start to
  `wpa_state=COMPLETED`; a targeted 2437 MHz scan found
  the AP first. Inside the 15 s deadline, with less
  margin than the WSL spike's roughly 4 s.
- Demo unchanged: the build passes (after removing a
  stale partial `build_linux`), the ELF exits 0, and
  `test.py` passes in normal and AP-death modes.

Spike daemons were stopped and the leftover `wlan0.1`
deleted; `mac80211_hwsim` stays loaded with `wlan0` and
`wlan1` down, as after any demo run. No file changed
besides this entry.

### Bucket 2 — deferred station events (2026-12-15)

- What: `STA_CONNECTED` then `GOT_IP` are posted by a
  one-shot task 100 ms after `esp_wifi_connect()`
  returns, not inline where `wpa_state=COMPLETED` is
  seen.
- Why: hal connect blocks until association completes,
  and the first inline version raced
  `WifiRadio::start_station()`, which stores
  `connecting` after `esp_wifi_connect()` returns. The
  event task processed `GOT_IP` first and that store
  overwrote `connected`, so the snapshot stayed
  `connecting` and the demo timed out.
- Resolution: `deliver_station_connected()` in
  `wifi_driver_hwsim.cpp` posts the pair after the
  delay (the chip driver delivers asynchronously too)
  and re-checks `wpa_state=COMPLETED` plus a running
  station first, which drops a stale pair after a
  disconnect. `liblogic`, `mcgowan`, and the stub
  `donny` are untouched. Interface polling in
  `esp_wifi_init()` implements the Bucket 1 race note.
  RSSI comes from `wpa_cli signal_poll`; hwsim often
  has no usable value there, so the documented
  synthetic -50 dBm is the fallback (the demo has
  logged both -30 and -50).

### Bucket 3 — fixed simulator BSS credentials (2026-12-15)

- What: while a station is configured, the single BSS
  broadcasts the fixed `STASSID` / `STAPASSWORD` (exported
  from `esp_wifi_hwsim.hpp`), not the typed station
  SSID/password and not the AP configuration. Bucket 6
  therefore types those fixed values into the station
  fields; real router credentials are never used for
  association (egress is still real, via the container
  netns). This supersedes Bucket 3's adoption bullets,
  including empty-password-means-open: the BSS is always
  WPA, so an empty or wrong typed password never
  associates.
- Why: adopting the typed password makes the supplicant
  match its own BSS by construction, so wrong-password
  checks in Buckets 3 and 6 could never fail; using the
  AP-config password instead would make Bucket 6's
  correct case depend on the separate AP password field.
  Fixed credentials are checked genuinely by hostapd in
  both directions. Resolved at review by the user.
- Hostapd stop fix: `hostapd_cli terminate` is unknown to
  this image's hostapd 2.10 (the daemon kept running and
  held `wlan0` against relaunch), a latent bug exposed by
  the first AP restart in this bucket.
  `terminate_hostapd()` now SIGTERMs and waits for exit,
  used by AP stop, the BSS restart, and the death
  simulation (which now really kills hostapd; `test.py`
  death mode still aborts as expected). The BSS restart
  on `set_config(STA)` posts no `AP_STOP`, because the
  reconfigure path leaves the AP untouched and its
  monitor would abort on one.

### Bucket 4 — hal_hwsim whole-archive link fix (2026-12-15)

- What: `hal_hwsim` is registered `WHOLE_ARCHIVE`, and
  `donny_hwsim`'s `main` requires `hal_hwsim` (as
  `wifi_hwsim`'s does).
- Why: the reused `donny/main/main.cpp` names no hal_hwsim
  symbol, so `ld` never pulled the driver object from
  `libhal_hwsim.a` (archive members are pulled only for
  pending undefined symbols), leaving every `esp_wifi_*`
  call undefined and letting `esp_netif_objects` in to
  duplicate `IP_EVENT`. `wifi_hwsim` linked only because
  its `main` references `thermo::hwsim::state()`.
- Resolution: whole-archive on the backend component, so
  selecting it always links the driver. Reuse of
  `exe/donny/main/` by relative path worked as planned;
  the stub `donny` target and sources are untouched.

### Bucket 5 — host-mode close reaps its container (2026-12-15)

- What: `close()` in host mode also stops running
  `donny-wifi` containers by compose label (`docker ps`
  plus `docker stop`) after terminating the compose
  process, and the service sets no TTY.
- Why: a host-mode smoke run showed terminating
  `docker compose run` kills the client but leaves its
  container running (bash defers SIGTERM while waiting
  on the ELF, and `compose stop` does not track `run`
  containers), so `--rm` never fired and the container
  was orphaned. A TTY would also put terminal echo and
  line discipline on the protocol pipes.
- Resolution: label-based stop in
  `_stop_host_containers()` (mock-pinned in
  `test_donny.py`, re-smoked live: no container survives
  `close()`). The `dev.py up`/`down` live cycle was not
  run — the long-running `dev` container is in active
  use on this machine — but `up` is pinned to the literal
  `up -d dev` argv in `test_dev.py`, `cmd_up` is
  untouched, and compose `config` validates with and
  without the profile. Bucket 6 stops `dev` before host
  mode anyway (the 8080 caveat).

### Bucket 6 — connectivity test task on linux (2026-12-15)

- What: removed the `#if !defined(CONFIG_IDF_TARGET_LINUX)`
  guard around `conn_test` task creation in
  `configuration_web.cpp`, contrary to the plan's
  "liblogic untouched" constraint.
- Why: the guard (meant for host suites, which never
  construct `ConfigurationWeb` and drive
  `ConnectivityTest` directly) also disabled the task in
  the linux simulator, so a page Test stayed `running`
  forever — observed live in `logs/202612150922.log`
  (one POST, about 110 polls, no station activity). The
  bug pre-dates this branch (stub `donny` likewise).
- Resolution: user-approved fix in this branch. The task
  now runs on linux exactly as on chip; the consolidated
  host suites pass unchanged. No other liblogic change.

### Bucket 6 — supplicant restart race, driver reboot wait (2026-12-15)

- What: `stop_station()` now terminates wpa_supplicant
  through `terminate_supplicant()` (wpa_cli terminate,
  wait for exit, escalate to SIGTERM, remove the stale
  control socket), and `test_donny_host.py --save` waits
  for the page to go down before waiting for it to
  return, tolerating transient connection errors while
  polling.
- Why: the first E2E run's restart-on-boot phase showed
  a relaunched supplicant failing with `ctrl_iface exists
  and seems to be in use` — the old daemon had not exited
  when its replacement started (same class as the Bucket 3
  hostapd fix) — and the driver's save flow raced the
  reboot, starting its re-test on the old ELF instance.
- Resolution: both fixed and re-run green. Session logs
  `logs/202612150944.log` and `logs/202612150944-1.log`
  hold the evidence (all stages green, wrong password
  rejected, boot connect from saved credentials at
  `Wifi station started STASSID`); they are git-ignored
  and the destination URL in them must stay out of the
  PR description (redact if excerpted). An external
  `docker exec wpa_cli status` probe timed out
  throughout phase 2 while the ELF's own polling
  connected fine, so boot association rests on the
  session-log lines above, not on that probe.
