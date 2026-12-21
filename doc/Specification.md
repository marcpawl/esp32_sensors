# Software Specification: ESP32 Solar-Powered Thermometer Logger

**Status:** Ready for implementation

A solar-powered, battery-backed ESP32-S3 that samples three DS18B20
thermometers on a shared 1-Wire bus and uploads readings to a remote URL over
WiFi at a configurable cadence. A power switch removes power from the
board, and a separate mode switch selects Configure (ON) or Run (OFF).
Between samples the device uses **deep sleep** to minimize power; the
sample buffer and Wi-Fi connection cache live in **RTC memory** so they
survive sleep and backoff reboots.

---

## Table of Contents

1. [Development Environment](#1-development-environment)
2. [Hardware](#2-hardware)
3. [Operating Modes](#3-operating-modes)
4. [Sample Buffer (RTC Memory Only)](#4-sample-buffer-rtc-memory-only)
5. [Configuration](#5-configuration)
6. [HTTPS Server (Configure Mode)](#6-https-server-configure-mode)
7. [LED Semantics](#7-led-semantics)
8. [RTC Memory Layout](#8-rtc-memory-layout)
9. [Firmware Updates](#9-firmware-updates)
10. [Payload Format](#10-payload-format)
11. [Power Budget — Hourly, Batched, Deep Sleep](#11-power-budget--hourly-batched-deep-sleep)
12. [Open Questions](#12-open-questions)

---

## 1. Development Environment

| Item | Value |
|---|---|
| Host OS | Linux Mint |
| Container runtime | Docker |
| Container image | `marcpawl/esp-idf:20261207` (prebuilt) |
| Source language | **C++26** (GNU extensions, `-std=gnu++26`) |
| Target framework | ESP-IDF v6.1 |

### Why This Image

`marcpawl/esp-idf:20261207` is the **prebuilt, published** development image.
It extends the official `espressif/idf:release-v6.1` image (the officially
supported build environment for ESP-IDF: cross-compiler toolchain, CMake,
Ninja, Python virtual environment, and all required packages) with this
project's tooling — `gh`, PyGithub, esp-clang (which supplies the
`clang-format` used by the pre-commit hook),
and `pycodestyle` (which enforces PEP 8 on the Python sources).

The tag is **date-stamped and never moved**, and it is pinned in exactly two
places: `docker-compose.yml` (`image:`) and `scripts/dev.py` (`DEV_IMAGE`). CI
pulls the same tag, so developers and CI build with an identical toolchain, and
a build never silently picks up a newer upstream image.

To change the image, publish a **new** date-stamped tag rather than moving an
existing one (see `Developer.md`, "Updating / publishing the dev image").
`./scripts/dev.py self-check` fails if the two pins disagree.

### Container Usage

Developers and CI pull the image and run tasks through `scripts/dev.py`, which
supplies the user mapping and environment flags described below:

```bash
# Pull the pinned image (host only; not run inside a container)
./scripts/dev.py pull       # == docker pull marcpawl/esp-idf:20261207

# Build the firmware, run the host tests, check formatting
./scripts/dev.py build
./scripts/dev.py test-linux
./scripts/dev.py format-check
```

An interactive shell with the ESP-IDF environment already sourced:

```bash
docker compose run --rm dev
```

The equivalent ad-hoc form, if a command must bypass `dev.py`:

```bash
docker run --rm -v $PWD:/project -w /project -u "$(id -u):$(id -g)" \
  -e HOME=/tmp -e CCACHE_DIR=/tmp/.cache/ccache \
  marcpawl/esp-idf:20261207 idf.py build
```

> **Docker note (Linux):** Your user must have access to the Docker daemon
> (typically via the `docker` group) and to the serial device (via the
> `dialout` group). Add with:
> ```bash
> sudo usermod -aG docker,dialout $USER
> ```
> then log out and back in.

**File ownership and `HOME`:** A bind mount does not translate uids, so the
container is run as the **calling** user (`--user "$(id -u):$(id -g)"`): every
file it writes into the project is owned by that user on the host, with no
`chown` and no user-namespace remapping.

The image's own user is uid 1000, which owns `/home/dev`. Any other uid — a
normal host user, or GitHub's runner at uid 1001 — has no passwd entry inside
the image, so `$HOME` resolves to `/` and tools that cache there fail
(`ccache: error: Permission denied`). `scripts/dev.py` therefore exports
`HOME=/tmp` and `CCACHE_DIR=/tmp/.cache/ccache` for every uid except 1000; uid
1000 keeps `/home/dev` and its persisted cache volume.

### CLion Configuration Notes

**Dev Container:** CLion 2026.2 attaches to the same compose `dev` service via
`.devcontainer/devcontainer.json` (which reuses `docker-compose.yml` and never
defines its own image). CLion pulls the pinned image when it is not cached and
starts the container on demand.

- Point CLion at the standard Docker socket (`unix:///var/run/docker.sock`).
- Select the `marcpawl/esp-idf:20261207` image (or open the repo as a Dev
  Container, which takes it from `docker-compose.yml`).
- CLion will run commands inside the container transparently.

**ESP-IDF environment in CLion:** Inside the container, ESP-IDF's environment
is already sourced by the image entrypoint, so the environment-file mechanism
is typically unnecessary. IDE-driven processes (CMake, compilers, CLion itself)
do not run that entrypoint, so `.devcontainer/devcontainer.json` exposes
`IDF_PATH`, `IDF_TOOLS_PATH=/opt/esp`, and the toolchain `PATH` explicitly. The
image keeps its tools under `/opt/esp` — **not** the classic per-user
`~/.espressif`. If a new image is published, re-derive the `PATH` list from
`. $IDF_PATH/export.sh && echo $PATH` inside the container.

**Serial monitor in CLion:** The host `/dev` tree is bind-mounted into the
container, so serial devices appear automatically (no `--device` flag needed);
access is granted by the `dialout` group via `group_add`. Alternatively, use
CLion's built-in terminal to run `idf.py monitor`.

**Recommended workflow:** Use CLion for editing, code navigation, and CMake
configuration; use CLion's built-in terminal (`Alt+F12`) for `idf.py`
operations (build, flash, monitor, menuconfig) or run `scripts/dev.py` tasks
from the Run toolbar.

### C++26 Configuration

ESP-IDF v6.1 compiles C++ code using **C++26 with GNU extensions**
(`-std=gnu++26`) by default for chip targets. The toolchain includes GCC 15.2.0
(Xtensa `esp-15.2.0_20251204`), which is required for ESP-IDF v6.0 and later.
No per-component compiler flag is needed to enable C++26 — it is the default
standard.

For components that mix C and C++, ensure `app_main` is declared with C
linkage:

```cpp
extern "C" void app_main(void);
```

### C++26 Feature Notes for Embedded

| Feature | Status on ESP-IDF |
|---|---|
| Coroutines | Supported by GCC 15, but avoid heavy use — stack consumption is hard to bound on embedded |
| Concepts / `requires` | Fully supported; useful for compile-time interface constraints |
| `std::expected` | Likely available with GCC 15's libstdc++; verify in-container |
| Modules (`.cppm`) | **Avoid.** ESP-IDF's build system is header-based; C++ modules are not integrated with `idf_component_register` |
| Exceptions / RTTI | Disabled by default in ESP-IDF for code-size reasons; enable explicitly in `menuconfig` if needed |
| `std::format` | Heavy; prefer ESP-IDF's `ESP_LOGI` for logging |

**Recommended practice:** Use C++26 where it improves safety and clarity
(concepts, `constexpr`, `std::array`, `std::span`, `std::optional`), but keep
code compatible with embedded constraints. Avoid features that pull in large
runtime support.

### C/C++ Interop

ESP-IDF is C-first. All ESP-IDF APIs are C functions and structs. Key interop
rules for C++:

1. `app_main` must be `extern "C"`.
2. FreeRTOS types (`TaskHandle_t`, `QueueHandle_t`, etc.) are opaque C pointers
   — safe to store in C++ classes.
3. Designated initializers follow **C++ rules**, not C rules. C++26 prohibits:

   - out-of-order designators;
   - nested designators;
   - mixing designated and regular initializers;
   - designated array initialization.

When adapting ESP-IDF C examples, restructure these initializers.
4. Prefer `constexpr` and `static_assert` over macros where C++ equivalents
   exist.

### Build System Integration (C++)

- Create a `main` component (or a custom component) with `CMakeLists.txt`.
- Register sources with `idf_component_register()`.
- Declare component dependencies explicitly (`REQUIRES` or `PRIV_REQUIRES`).
- For C++ source files, no special flag is needed for C++26; it is the default.

Example `mcgowan/main/CMakeLists.txt` (the firmware component):

```cmake
idf_component_register(
    SRCS "main.cpp" "sensor.cpp" "config.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_wifi nvs_flash driver esp_http_client
)
```

---

## 2. Hardware

See [Wokwi diagram.json](../wokwi/diagram.json) for the hardware
layout.


### 2.2 Power Design

A power switch controls power to the regulator and the ESP32. A separate
mode switch selects Configure (ON) or Run (OFF).

Turning the power switch off removes all power from the ESP32; the
battery continues charging.


---

## 3. Operating Modes

### 3.1 Power Switch Off

No firmware is running. No power to the ESP32; the battery continues
charging.

### 3.2 Mode Switch On — CONFIGURE MODE

1. Both LEDs ON (solid).
2. WiFi **AP + station (APSTA)** mode (credentials from NVS, factory default
   first boot). The station interface is enabled even when no SSID is saved, so
   a connectivity test never has to restart the driver and drop the AP. When a
   station is configured it connects, and reconnects with exponential backoff
   (1 s doubling to 30 s) after an unexpected disconnect.
3. **HTTPS server** on port 443.
4. Config page at `/`. It shows the running firmware version, a
   **Test connectivity** button that checks the entered station, NTP host,
   and destination without saving them, and an **Update firmware** button
   that checks the same values and offers a newer release for confirmation
   before applying it (§9.4).
5. **Factory restore:** a continuous hold of the RESTORE button (GPIO 15)
   from Configure-mode entry shows `LedState::kConfig_reset`. After 10 s
   in total, including the 500 ms boot debounce, the gesture arms;
   releasing it erases the whole NVS partition and reboots to the
   built-in defaults. A release before it arms cancels the gesture for
   that boot, and a press that begins after Configure mode is running is
   ignored.

### 3.3 Mode Switch Off — RUN MODE

On boot (which occurs on every deep-sleep wake), firmware detects Run.

1. Both LEDs briefly ON (self-test), then off.
2. Read battery voltage; initialize / evaluate the power state machine (§3.6).
3. Read all three DS18B20s (°C) — **no bus scan needed**; ROM IDs are cached in
   RTC (§8).
4. Append a sample record (age + battery + 3 temps) to the **RTC buffer** (§4).
5. If buffer ≥ batch size **and** power state allows transmission → upload
   (§3.5). A successful upload may also apply an automatic firmware update
   before sleep (§9.3).
6. Otherwise → deep sleep until next sample.
7. On upload failure → exponential backoff via RTC memory (§3.7); Wi-Fi cache
   is **cleared** on comms failure (§3.10).
8. Between wake events → **deep sleep** (§3.8).

### 3.4 Sampling Loop (Run Mode)

Each deep-sleep wake is effectively a reboot; state is restored from RTC memory
before the cycle proceeds.

1. Read battery voltage (mV).
2. Read all three DS18B20s (°C) using cached ROM IDs (no bus enumeration).
3. Append sample to RTC buffer.
4. If buffer ≥ batch size **and** TX allowed → upload (§3.5).
5. Else → deep sleep for `interval_s`.

Each wake connects the station before taking the sample. NTP syncs only when
more than 23 hours have passed since the last successful sync, on first boot,
or when the system clock is behind the stored timestamp. A skipped NTP sync
still connects Wi-Fi and POSTs measurements.

### 3.5 Batch Upload

Configurable **Batch Size N** (integer ≥ 1): 1 = every sample; 24 = daily.

When the buffer reaches **N** and power permits:

1. Green LED ON.
2. Connect to Station WiFi using the **cached connection parameters** (§3.9) if
   valid, else a full connect.
3. POST batched JSON (§9). Temperatures °C one decimal; battery mV integer.
4. On success:
   - Green LED 200 ms pulse.
   - Clear RTC buffer.
   - `fail_count = 0`.
   - Update Wi-Fi cache (BSSID, channel, IP) in RTC memory.
   - Deep sleep until next sample.
5. On failure → §3.7, and clear Wi-Fi cache per §3.10.
6. After a successful upload, if automatic updates are enabled and the
   receiver reported a strictly newer stable release, apply it in this
   cycle (§9.3).

### 3.6 Low-Battery Behavior — High-Water / Low-Water Hysteresis

| Threshold | Config key | Meaning |
|---|---|---|
| Low Water | `batt_low_mv` | Below → transmission disabled |
| High Water | `batt_high_mv` | Above → transmission re-enabled |

Constraint: `batt_high_mv > batt_low_mv`.

```
        batt < LOW_WATER                batt > HIGH_WATER
TX_OK ─────────────────► TX_INHIBITED ─────────────────► TX_OK
```

**Rules:**

1. On boot: `batt ≥ batt_high_mv` → **TX_OK**; else **TX_INHIBITED**.
2. In **TX_OK**, `batt < batt_low_mv` → **TX_INHIBITED**.
3. In **TX_INHIBITED**, `batt > batt_high_mv` → **TX_OK**.
4. Voltage sampled at every wake.
5. Buffered samples accumulate while inhibited; resumed batches include all
   buffered samples with correct `age_s`.
6. Buffer overflow → drop oldest (§4.2).
7. LED: red 500 ms blink every 10 s while inhibited.

**Defaults (Li-ion):** `batt_low_mv = 3400`, `batt_high_mv = 3700`.

### 3.7 Error Handling — Exponential Backoff via RTC Memory

On any upload failure:

1. Red LED ON.
2. `fail_count++` (RTC).
3. `backoff_s = min(retry_base_s × 2^(fail_count − 1), retry_max_s)`, defaults
   60 → 3600.
4. Deep sleep `backoff_s`, then **reboot**, retry.
5. On success: `fail_count = 0`.

| Failures | Backoff |
|---|---|
| 1 | 60 s |
| 2 | 120 s |
| 3 | 240 s |
| 4 | 480 s |
| 5 | 960 s |
| 6 | 1920 s |
| 7+ | 3600 s |

> Backoff applies only to transmission failures, not low-battery inhibition.

### 3.8 Deep Sleep Between Samples

Deep sleep is used between sample events **and** between backoff retries.

```c
esp_sleep_enable_timer_wakeup(sleep_s × 1e6);
esp_deep_sleep_start();
```

| Aspect | Value |
|---|---|
| Sleep current | ~10 µA |
| RAM retained | No (regular RAM lost) |
| RTC memory retained | Yes |
| Wake behavior | Full reboot; firmware restores state from RTC |

**No bus scan on wake:** DS18B20 ROM IDs are stored in RTC memory (§8), so the
1-Wire bus is read directly by address. This saves the ~1 s enumeration cost on
every wake.

### 3.9 Wi-Fi Connection Caching (RTC)

Before each deep sleep, the following are stored in RTC memory:

| Field | Size | Notes |
|---|---|---|
| `bssid` | 6 B | AP MAC address |
| `channel` | 1 B | Wi-Fi channel |
| `ip` | 4 B | Assigned IP (if static/DHCP-cached) |
| `valid` | 1 B | Cache validity flag |
| `ntp_time` | 4 B | Last successful NTP sync (Unix epoch); 0 = never synced |

The AP cache is a three-state value: **not stored** (cold boot),
**not valid** (cache cleared), or **valid** (carries BSSID and channel).
Clearing the AP cache moves it to not valid and leaves `ntp_time` untouched.

On wake, firmware attempts a **fast reconnect** using cached BSSID/channel/IP.
This bypasses scanning and DHCP, reducing connect time from ~7.5 s to ~0.5 s
and saving ~85 % of the connect energy.

If the fast reconnect fails, firmware falls back to a full connect (scan +
DHCP), and updates the cache on success.

### 3.10 Cache Invalidation on Communication Failure

**The Wi-Fi connection cache is cleared on any communication failure.**

**Cache-clear triggers:**

1. Fast reconnect fails using cached parameters.
2. Full connect (scan + DHCP) fails.
3. TCP connect to destination URL fails.
4. TLS handshake fails.
5. HTTP request times out or returns non-2xx.
6. Any DNS resolution failure.

**Cleared fields:** `bssid`, `channel`, `ip`, `valid = 0`.

**Retained across clear:** `fail_count` (for backoff sequencing), sample buffer
(data is not discarded).

---

## 4. Sample Buffer (RTC Memory Only)

Regular RAM is lost on deep sleep, so the sample buffer lives **exclusively in
RTC memory**.

### 4.1 Record Format

| Field | Size | Notes |
|---|---|---|
| `age_base` | 4 B | Seconds since boot at sample time |
| `batt_mv` | 2 B | Battery voltage in mV (uint16) |
| `t1`, `t2`, `t3` | 2 B each | Temperature × 100 as int16, in °C, or `0x8000` = null |

≈ 12–18 bytes per sample.

### 4.2 RTC Buffer

- ESP32 RTC slow memory: ~8 KB usable → **~450 compact samples**.
- **On overflow: drop the oldest sample** (FIFO eviction).
- Cleared after successful upload.
- Accumulates freely while in **TX_INHIBITED**.
- **Lost on power-off** (power switch off, battery removal). Acceptable per
  §11.2.

### 4.3 Persistence

The RTC buffer survives:

- Deep sleep wake-ups.
- Backoff reboots.
- Watchdog resets caused by firmware.

It does **not** survive:

- Power switch off (power removed).
- Battery depletion.
- Firmware reflash.

---

## 5. Configuration

### 5.1 Configure Page Sections

#### 5.1.1 Network & Upload

| Field | Type | Editable | Validation |
|---|---|---|---|
| AP SSID | string | Yes | 1–32 chars |
| AP Password | string | Yes | 8–63 chars |
| Station SSID | string | Yes | 0–32 chars; empty means no station |
| Station Password | string | Yes | 8–63 chars, or empty for an open network |
| Data Destination URL | string | Yes | Empty, or a Google Apps Script `https://script.google.com/.../exec` URL, 1–1024 chars |
| Data Collection Interval | choice box | Yes | One of the polling choices below; default `1 hour` (`3600` s) |
| Error Retry Interval (base) | integer seconds | Yes | > 0 |
| Error Retry Interval (max cap) | integer seconds | Yes | ≥ base |
| Batch Size N | integer | Yes | ≥ 1 |
| Device Name | string | Yes | 1–32 chars |
| NTP Server | string | Yes | 1–64 chars, no port; default `time.nrc.ca` |
| Automatic firmware update | checkbox | Yes | Default off; enabled means a newer release is applied after a successful readings POST (§9.3) |

Data Collection Interval is a closed choice box with no free-text entry.
The choices, by label and stored seconds, are:

- 10 minutes — `600` s
- 15 minutes — `900` s
- 20 minutes — `1200` s
- 30 minutes — `1800` s
- 1 hour — `3600` s
- 2 hours — `7200` s
- 4 hours — `14400` s
- 6 hours — `21600` s
- 8 hours — `28800` s
- 1 day — `86400` s

The server accepts only those ten values. Any other posted value is rejected
with an inline field error and is not written to NVS.

#### 5.1.2 Battery — Thresholds & Calibration

| Field | Type | Editable | Validation |
|---|---|---|---|
| Low Water (mV) | integer | Yes | > 0 |
| High Water (mV) | integer | Yes | > Low Water |
| Divider R_top (Ω) | integer | Yes | > 0 |
| Divider R_bottom (Ω) | integer | Yes | > 0 |
| ADC calibration factor | float | Yes | ~1.0 |
| ADC calibration offset (mV) | integer | Yes | default 0 |
| Divider gating enabled | bool | Yes | default false |

#### 5.1.3 Device ID → Name Mapping

| ROM ID (read-only) | Friendly Name (editable) |
|---|---|
| `28FF64A1B21603C4` | `outside` |
| `28FF3B2C7716042F` | `greenhouse` |
| `28FFAA19C31604D1` | `water_tank` |

The ROM ID is shown as the uppercase 16-character hex form of the 8-byte
on-wire ID (family byte first, CRC last), for example `28FF64A1B21603C4`. The
friendly name defaults to that ROM ID when it is empty or only spaces. Names
must be 1–32 printable ASCII characters (`0x20`–`0x7E`) and unique
case-insensitively.

The Current Temp column is not persisted in `ConfigurationData` and is not
rendered by this feature; sensor discovery and temperature display are out of
scope here.

#### 5.1.4 Firmware

The Firmware section shows the running version tag embedded at build time
(§9.1), an **Update firmware** button, and a status area with
`aria-live="polite"`. The button runs a connectivity test through `/test`,
then shows the current and latest tags and asks for confirmation before
posting the checked tag to `/update`. The status area never shows download
progress. The automatic-update checkbox is saved with the rest of the form;
see §5.1.1 and §9.3.

### 5.2 NVS Storage

Namespace: `thermo_cfg`

| Key | Type | Default |
|---|---|---|
| `ap_ssid` | string | `ESP32-Thermo-XXXX` |
| `ap_pass` | string | `configme123` |
| `ap_channel` | u8 | `1` |
| `ap_max_clients` | u8 | `4` |
| `ap_visibility` | u8 | `1` (visible; `0` is hidden) |
| `sta_ssid` | string | `""` |
| `sta_pass` | string | `""` |
| `dest_url` | string | `https://script.google.com/macros/s/DEPLOYMENT_ID/exec` |
| `ntp_host` | string | `time.nrc.ca` |
| `interval_s` | u32 | `3600` |
| `retry_base_s` | u32 | `60` |
| `retry_max_s` | u32 | `3600` |
| `batch_size` | u32 | `1` |
| `batt_low_mv` | u32 | `3400` |
| `batt_high_mv` | u32 | `3700` |
| `batt_r_top` | u32 | `100000` |
| `batt_r_bot` | u32 | `100000` |
| `batt_cal_gain` | float | `1.0` |
| `batt_cal_offset` | i32 | `0` |
| `batt_gate_en` | bool | `false` |
| `dev_name` | string | `esp32-thermo` |
| `ntp_server` | string | `time.nrc.ca` |
| `auto_update` | bool | `false` |
| `sensor_names` | blob | no mappings |

`sensor_names` holds all sensor mappings in one blob, not one key per device:
an NVS key is limited to 15 characters, and a per-ROM key such as
`map_<ROMID>` would need 20. Byte 0 is the entry count (0–3), then each entry
is the 8-byte on-wire ROM ID followed by a 1-byte name length and that many
name bytes. The maximum size is `1 + 3 × (8 + 1 + 32) = 124` bytes. A missing
key means no mappings; a structurally invalid blob reads as no mappings.

> **Factory restore:** the Configure-mode reset gesture erases the whole
> NVS partition with `nvs_flash_erase()`, not only the `thermo_cfg`
> namespace, then reboots. The next boot recreates the defaults.

### 5.3 Save Handler — NTP Sync and `saved_time`

On `POST /save`:

1. Validate all submitted fields.
2. If validation fails, re-render the form with error messages; `saved_time`
   is **not** updated.
3. Persist all validated fields to NVS.
4. **Connect to the configured NTP server** and obtain the current UTC time.
5. Store the UTC time (Unix epoch) as `saved_time` in NVS.
6. Redirect to `/saved`.

**NTP failure handling:**

- Retry up to 3 times with a short timeout (e.g., 5 s each).
- If all retries fail, **do not update** `saved_time`; persist the rest of the
  configuration. Display a warning on `/saved`.

### 5.4 NTP Server Field

- **Default:** `time.nrc.ca`
- **User-editable:** Yes
- **Validation:** non-empty, valid hostname, no scheme prefix.
- **Usage:** Used only during the save handler (§5.3).

> **Confirmed:** `time.nrc.ca` is a valid NTP server provided by the National
> Research Council of Canada. NRC recommends using the hostname rather than IP.

---

## 6. HTTPS Server (Configure Mode)

| Method | Path | Purpose |
|---|---|---|
| GET | `/` | Config form with version and update controls |
| GET | `/config.js` | Cacheable config-page script |
| POST | `/config` | Validate and persist changed fields, then reboot |
| POST | `/test` | Start a connectivity test from the submitted fields |
| GET | `/test` | Poll connectivity-test results and update availability |
| POST | `/update` | Apply the checked newer stable release |
| GET | `/update` | Poll the manual-update status |

### 6.1 `/test` Response Format

The snapshot reports each stage's state (`untested`, `running`, `success`,
or `failure`) plus the destination's update fields: `latest` is the reported
release tag or `null`, and `available` is true only when it is strictly newer
than the running tag.

```json
{
  "run": 3,
  "running": false,
  "station": {
    "state": "success",
    "ip": "192.168.1.20",
    "rssi": -57,
    "reason": 0,
    "reason_text": ""
  },
  "ntp": { "state": "success", "epoch": 1780000000 },
  "destination": {
    "state": "success",
    "failure": "none",
    "http_status": 200
  },
  "latest": "v0.1-20261220",
  "available": true
}
```

### 6.2 `/update` Response Format

`GET /update` returns `state` (`idle`, `starting`, `pending`, `running`,
`success`, or `failure`) and `latest` (the tag being applied, or `null`):

```json
{ "state": "pending", "latest": "v0.1-20261220" }
```

---

## 7. LED Semantics

Red indicates that samples are not being sent.

---

## 8. RTC Memory Layout

| Variable | Type | Purpose |
|---|---|---|
| `boot_count` | u32 | Diagnostics |
| `fail_count` | u8 | Consecutive upload failures |
| `tx_state` | u8 | `TX_OK` / `TX_INHIBITED` |
| `buffer` | `static_vector<SampleRecord, 256>` | Sample records; the valid count is the container's own size |
| `next_sample_at` | u32 | Absolute time of next sample |
| `rom_ids` | `static_vector<RomId, 3>` | Cached DS18B20 ROM IDs; the valid count is the container's own size |
| `wifi.bssid` | 6 B | Cached AP BSSID |
| `wifi.channel` | u8 | Cached Wi-Fi channel |
| `wifi.ip` | u32 | Cached IP address |
| `wifi.valid` | u8 | Cache validity flag |
| `last_upload_ok` | u8 | Diagnostics |

`interval_s` accepts only the ten polling choices listed in §5.1.1. An invalid
stored value is read back as the default `3600` s.

The buffer and the cached ROM IDs are fixed-capacity vectors with **inline**
storage, so each carries its own element count instead of a separate
`buffer_len` / `rom_count` counter. That removes the possibility of a count
disagreeing with the data it describes — a mismatched counter would make the
device read or upload stale RTC bytes after a firmware update changed the
layout. The whole block stays trivially copyable, so it is still restored
verbatim from the previous boot.

---

## 9. Firmware Updates

### 9.1 Version and Release Tags

The firmware embeds a version tag computed at build time from the git branch
and the UTC build date, for example `v0.1-20261220` on branch `v0.1`. The tag
format is `v<major>.<minor>[-<patch>]-<YYYYMMDD>`; the optional third numeric
component is allowed. A build without a parseable current tag never offers an
update.

The receiver reports the newest stable release tag in its success body
([spreadsheet.md](spreadsheet.md)). The device compares tags by numeric
version components first, then by date. A release is offered only when both
tags parse and the reported tag is strictly newer than the running tag.
Equal, older, downgrade, pre-release, draft, and malformed tags are refused.

### 9.2 Update Checks

Update checks ride on existing HTTP exchanges:

- `POST` of readings in Run mode: the receiver success body may include
  `latest`.
- `POST /test` and `GET /test` in Configure mode: the destination probe
  reads the same Apps Script URL and reports `latest` and `available` in
  its JSON snapshot.

A GitHub query failure or missing stable release returns plain
`{"ok":true}`, so an update check never fails a readings upload or a
connectivity test. The device does not make a separate update-check request.

### 9.3 Automatic Updates

The configuration page has an **Update firmware automatically after upload**
checkbox. It is optional, stored as `auto_update` in NVS, and defaults to
off.

When enabled, a successful readings POST whose response reports a strictly
newer stable release starts the OTA apply during the same wake cycle, before
the sensors are powered off and the device sleeps. On success the device
reboots into the new image. On failure it logs the reason, keeps the current
firmware running, and continues the normal sleep cycle; a later cycle can
retry. The option does not download when the response has no `latest`,
reports an older or equal tag, or the readings POST itself failed.

After a successful update, the rebooted image may post readings promptly in
the same window; the sheet's duplicate-timestamp rule accepts that extra
posting.

### 9.4 Manual Updates

In Configure mode the configuration page shows the running version tag, an
**Update firmware** button, and a status area. Pressing the button runs the
existing connectivity-test request and polling flow using the values
currently in the form. When the check completes:

- if no strictly newer stable release exists, the page reports that no
  update is available and changes nothing;
- otherwise the page shows the current and latest tags and asks for
  confirmation before applying.

On confirmation the browser posts the checked tag to `POST /update`. The
configure task returns the `202` response and then applies the release
without showing download progress. `GET /update` reports the states in
§6.2 with the tag being applied. On success the device requests a reboot. On
failure the current firmware keeps running and the page reports the failure.

Configuration saves, connectivity-test starts, and update starts are
rejected with HTTP `409` while a manual update is active. `/test` and
`/update` also reject starts while the other run is active. The server only
starts an update for the tag the last `/test` reported as available.

### 9.5 Release Artifacts and Partition Layout

The release workflow publishes one GitHub Release per version branch and UTC
date. Its asset is the application image only, named `mcgowan.bin`; the
bootloader and partition table are never part of the OTA asset. The OTA URL
is:

`https://github.com/marcpawl/esp32_sensors/releases/download/<tag>/mcgowan.bin`

The firmware target's confirmed 16 MB flash uses a dual-OTA layout with no
factory partition:

| Name | Type | Offset | Size |
|---|---|---|---|
| `nvs` | data/nvs | `0x9000` | `0x6000` (24 KiB) |
| `otadata` | data/ota | `0xf000` | `0x2000` (8 KiB) |
| `ota_0` | app/ota_0 | `0x20000` | `0x7F0000` (8128 KiB) |
| `ota_1` | app/ota_1 | `0x810000` | `0x7F0000` (8128 KiB) |

### 9.6 TLS Verification and Rollback

The OTA download uses ESP-IDF's HTTPS OTA API with mbedTLS certificate-bundle
verification against GitHub's HTTPS endpoint. It writes the image to the
inactive OTA slot and switches the boot slot only after the complete image is
validated. Any transport, certificate, image, or flash error leaves the
current image as the boot target and reports failure without rebooting.

Rollback is enabled with `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`. The
bootloader marks a newly booted image pending until the normal startup path
has initialized state and reached mode dispatch; the application then marks
the running image valid. If the new image crashes, resets, or loses power
before that point, the bootloader rolls back to the previous image.

OTA cannot change the partition table or bootloader. Existing boards flashed
with the previous single-app layout need one USB reflash of the new
bootloader and partition table; later releases update over the air.

---

## 10. Payload Format

The samples are posted to a Google spreadsheet described in
[spreadsheet.md](spreadsheet.md)


---

## 11. Power Budget — Hourly, Batched, Deep Sleep

### 11.1 Assumptions

| Parameter | Value |
|---|---|
| Collection interval | 3600 s |
| Batch size N | 24 |
| Active sample | ~2.5 s @ 40 mA |
| Active upload | ~1.5 s @ 120 mA (cached) |
| Deep sleep | ~10 µA |
| Regulator Iq | 50 µA |
| Divider Iq | 0 µA (gated) |
| Charge controller Iq | **TBD** |

### 11.2 Per-Day Energy (gated divider)

| Phase | Current | Duration/day | Charge (mAs/day) |
|---|---|---|---|
| Sample (×24) | 40 mA | 60 s | 2,400 |
| Upload (×1, cached) | 120 mA | 1.5 s | 180 |
| Deep sleep | 10 µA | 86,338 s | 863 |
| Regulator Iq | 50 µA | 86,400 s | 4,320 |
| Charge controller Iq | TBD | 86,400 s | TBD |
| **Total (excl. TBD)** | — | — | **≈7,763 mAs ≈ 2.16 mAh/day** |

**Average current:** ≈ **0.25 mA**.

### 11.3 Battery Life (No Sun)

| Battery | Deep-sleep + caching |
|---|---|
| 1000 mAh | ~460 days |
| 2000 mAh | ~925 days |
| 5000 mAh | ~2,300 days |

### 11.4 Solar Panel Sizing

Daily energy ≈ 2.16 mAh/day @ 3.7 V ≈ **8 mWh/day**. With 0.504 efficiency and
3 sun hours:

```
Panel ≈ 8 / 0.504 / 3 ≈ 5.3 mW
```

| Path | Recommended panel |
|---|---|
| Gated divider | **20–50 mW (5 V)** |
| Ungated divider | **50–100 mW (5 V)** |

---

## 12. Open Questions

1. **Charge controller** — TBD (quiescent current matters most now that
   everything else is ~250 µA).
2. **Buffer persistence across power-off** — acceptable to lose buffered
   samples when the power switch is off? (Current answer: yes.)
3. ~~Light sleep vs. deep sleep~~ — **resolved: deep sleep + caching.**
4. **Default thresholds** — `3400 / 3700 mV` correct for your chemistry?
5. ~~Battery ADC pin~~ — **resolved: GPIO 34 with divider.**
6. ~~Buffer cap during inhibition~~ — **resolved: drop oldest sample.**
7. ~~JSON number formatting~~ — **resolved: one decimal place.**
8. ~~Rounding mode~~ — **resolved: round-half-away-from-zero.**
9. **Temperature serialization form** — `%.1f` JSON numbers still recommended;
   confirm.
10. ~~Divider gating~~ — **resolved: gating recommended; configurable flag
    default false.** Confirm MOSFET in hardware.
12. **Battery voltage in `/scan`** — raw mV only, or add derived percentage?
13. **Absolute scheduling** — track `next_sample_at` in RTC to avoid
    drift? **Recommendation: yes.**
14. **Wi-Fi cache invalidation on total failure** — also clear when
    `fail_count` exceeds threshold (e.g., 5)? **Recommendation: yes.**
15. ~~NTP server default confirmation~~ — **resolved: `time.nrc.ca` confirmed
    valid.**
16. ~~Docker vs. Podman~~ — **resolved: Docker.**
