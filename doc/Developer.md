# Developer environment

## Terminology

- **Host:** the computer running Docker. Physical connections to the
  development board are made from the host.
- **Development board:** the ESP32 development board.
- **Container:** the Docker container used for development. It contains the
  ESP-IDF toolchain.
- **IDE:** the integrated development environment. In this setup, CLion runs
  on the host and connects to the container for development.

## Hardware setup

Connect the USB 3.0 SuperSpeed four-port hub to the front-left USB-C port.

- Connect hub USB1 to **S** (Serial) on the ESP32 dev board.
- Connect hub USB2 to **V** (Volt) on the ESP32 dev board.

Use the buttons on the hub to disable USB1 and USB2.

Wait 30 seconds.

Use the buttons on the hub to enable USB1 and USB2; the ESP32 dev board should
have a red light.

From the host, verify that the ESP32 board is detected:

```console
$ dmesg | tail -n 20 | grep USB
[159528.424091] usb 1-1.1: USB disconnect, device number 8
[159530.816063] usb 1-1.1: new full-speed USB device number 9 using xhci_hcd
[159530.916971] usb 1-1.1: New USB device found, idVendor=1a86, idProduct=55d3, bcdDevice= 4.45
[159530.916987] usb 1-1.1: New USB device strings: Mfr=0, Product=2, SerialNumber=3
[159530.916993] usb 1-1.1: Product: USB Single Serial
[159530.925207] cdc_acm 1-1.1:1.0: ttyACM0: USB ACM device
$
```

If ESP-IDF is installed on the host, you can also check the board with:

```console
$ esptool --port /dev/ttyACM0
```

## Docker environment setup

The development container uses the **prebuilt** image
`marcpawl/esp-idf:20261207`. It carries ESP-IDF v6.1 and the project tooling:

- `gh` and PyGithub for repository work
- `esp-clang` for compiler checks
- `pycodestyle` for Python checks
- `gdb` for debugging the linux-target simulator inside the container
- `hostapd`, `wpa_supplicant`, `iw`, `ip`, and `dnsmasq` for the opt-in
  Linux WiFi integration

The tag is pinned in `docker-compose.yml`, never moves, and is used by CI, so
there is nothing to build on a fresh machine — just pull it.

Pull the image and start the container:

```console
$ ./scripts/dev.py pull
...
$ ./scripts/dev.py up
...
$ ./scripts/dev.py shell esptool --port /dev/ttyACM0 chip-id
esptool v5.4.0
Connected to ESP32-S3 on /dev/ttyACM0:
Chip type:          ESP32-S3 (QFN56) (revision v0.2)
Features:           Wi-Fi, BT 5 (LE), Dual Core + LP Core, 240MHz, Embedded PSRAM 8MB (AP_3v3)
Crystal frequency:  40MHz
MAC:                a4:cb:8f:d9:83:68

Stub flasher running.

WARNING: ESP32-S3 has no chip ID. Reading MAC address instead.
MAC:                a4:cb:8f:d9:83:68

Hard resetting via RTS pin...
$
```

The container is now ready for use with ESP-IDF.

Configure the environment:

```console
$ rm -rf mcgowan/build_esp32s3
$ ./scripts/dev.py shell -C mcgowan idf.py -B build_esp32s3 fullclean
$ ./scripts/dev.py shell -C mcgowan idf.py -B build_esp32s3 set-target esp32s3
$
```

### GitHub CLI (`gh`) in the container: no SSH login

The image ships the [GitHub CLI](https://cli.github.com/) (`gh`), but **the
host's SSH keys do not log it in**. `gh` is an API client: `git push` uses
`~/.ssh`, while `gh pr create`, `gh release`, `gh api`, and the rest call the
GitHub REST API, which accepts only an OAuth token or a personal access token.
There are two independent ways to get an authenticated `gh` inside the
container, and both are configured:

#### 1. Pass the token through the environment (recommended)

`docker-compose.yml` declares `GH_TOKEN:` and `GITHUB_TOKEN:` with no value,
which makes compose take them from your host environment when they are set:

```console
$ export GH_TOKEN=$(gh auth token)     # host: the token gh is logged in with
$ ./scripts/dev.py shell gh auth status
github.com
  ✓ Logged in to github.com account <you> (GH_TOKEN)
```

`GH_TOKEN` takes precedence over any stored credential, and this path works
even when the host keeps its token in a **desktop keyring** — which the
container cannot reach, and which is the default on a desktop Linux install.
Because the value is never written to a file, it also stays out of the
committed `docker-compose.yml`. Note that an *unset* host variable passes
nothing (compose keeps the variable absent rather than making it empty), so a
machine without the variable simply gets an unauthenticated `gh`.

#### 2. Share the host's `gh` state

`docker-compose.yml` bind-mounts the host's `~/.config/gh` (read/write) at
both possible container homes, like `~/.ssh`, so when `gh auth login` stored
the token in `hosts.yml` the container reads the same login:

```console
$ ./scripts/dev.py shell gh auth status
```

Read/write on purpose: `gh auth login` inside the container then persists to
the host, so the container and the host keep a single login instead of two. If
the host stored its token in the keyring instead, `hosts.yml` holds only the
account name and this mount alone authenticates nothing — use path 1, or run
`gh auth login` on the host (or in the container, which then writes
`hosts.yml`).

If the host has no `~/.config/gh` at all (CI, a fresh machine), Docker creates
that directory as root when it satisfies the mount, so the container can read
it but not write it. `gh` still runs — it simply reports that you are not
logged in — and path 1 is the one to use there.

Check the host first — a token can expire or be revoked, and `gh` then reports
`The token in keyring is invalid`:

```console
$ gh auth status          # host
$ gh auth login -h github.com    # host, if it says the token is invalid
```

Only a token needs to be passed: the container reaches `github.com` over its
normal network access, and `GH_HOST` / enterprise hosts are not configured
here.

### SSH keys and pushing to GitHub from the container

The host's `~/.ssh` is bind-mounted (read-only) into the container at the same
place `ssh` looks for it, so `git push` works from inside the container with
the host's keys — nothing is copied into the image and there is no
per-developer key setup:

```console
$ ./scripts/dev.py shell ssh -T git@github.com
Hi <you>! You've successfully authenticated, but GitHub does not provide shell access.
```

It is mounted **read-only**: the container can authenticate but cannot modify
or delete the host's private keys or rewrite `known_hosts`. The one consequence
is that a host key missing from the host's `known_hosts` cannot be added from
the container — `ssh` fails with "Host key verification failed" rather than
prompting. Record it on the host first:

```console
$ ssh-keyscan github.com >> ~/.ssh/known_hosts
```

`ssh` insists that `~/.ssh` be `0700` and private keys `0600`, and that they be
owned by the running user. Those are the host's modes (the mount carries them),
which is why the container must run as your uid — see "How the container user
is handled" below. Like `~/.ssh`, the mount is declared twice in
`docker-compose.yml`, once per possible container `HOME`.

### SSH into the dev container

`scripts/dev.py ssh` connects from the host into the running dev container:

```console
$ ./scripts/dev.py ssh           # interactive login shell in /project
$ ./scripts/dev.py ssh ls -l     # run one command, as the container user
```

The command starts (or reuses) the long-running container with
`docker compose up -d dev`, connects to the sshd the image's entrypoint starts
on port 2222, and runs the command through a login shell, so the ESP-IDF
environment is sourced exactly as with `shell`.

Authentication uses the host's own keys: sshd reads `~/.ssh/authorized_keys`
and the `id_*.pub` files through the existing read-only `~/.ssh` mount, and
`dev.py ssh` uses the host's normal `ssh` configuration, keys, and agent.
Nothing is generated or copied. A host with no key needs one first:

```console
$ ssh-keygen -t ed25519
```

`docker-compose.yml` publishes the port on **loopback only**
(`127.0.0.1:${DEV_SSH_PORT:-2222}:2222`); set `DEV_SSH_PORT` when 2222 is taken
or when several checkouts run at once. The Dev Container reuses the same
service, so the same command enters the container CLion is attached to.

These settings live in the image, so a container from an image published before
the sshd setup cannot serve SSH. Rebuild and publish a new image tag as
described below.

### How the container user is handled

The container is run as **your own** UID/GID (`scripts/dev.py` passes
`--user "$(id -u):$(id -g)"`), so every file the build writes into the
bind-mounted checkout belongs to you on the host. No `chown` and no
user-namespace remapping is involved: a bind mount does not translate uids, so
the uid the container runs as *is* the uid the host sees.

The consequence is that the image's own user (uid 1000) is not used, so a
different uid has no passwd entry inside the image and `$HOME` resolves to `/`.
Anything caching there breaks — ccache reports
`ccache: error: Permission denied`. `scripts/dev.py` therefore sets `HOME=/tmp`
and `CCACHE_DIR=/tmp/.cache/ccache` for every uid except 1000 (uid 1000 owns
`/home/dev` and keeps it, including the persisted cache volume). GitHub's
runners are uid 1001, so CI depends on this.

### Real Linux WiFi (`mac80211_hwsim`)

The normal `dev` service has no WiFi privileges. The opt-in `wifi` service
runs as root with host networking and the `NET_ADMIN`, `NET_RAW`, and
`SYS_MODULE` capabilities, and mounts the host's `/lib/modules`. Treat it
as host-level privilege and use it only on a trusted development machine.
It never needs `sudo` inside the container.

The `wifi_hwsim` executable brings up a SoftAP on `wlan0` and a station on
`wlan1` through the same `espidfcpp::WifiRadio` API the firmware uses. The
`hal_hwsim` backend maps the driver calls to `hostapd` and
`wpa_supplicant`; all normal builds keep the deterministic stub. The
backend uses fixed interface names, so `wlan0` and `wlan1` must be free on
the host. Each `dev.py wifi` run is an ephemeral container, so its daemons
are stopped when the command exits.

The root aggregator builds the executable as the normal user, so the build
tree stays writable. Only the run needs the privileged container:

```console
$ ./scripts/dev.py build components/simulator/exe/wifi_hwsim
$ ./scripts/dev.py wifi \
    "components/simulator/exe/wifi_hwsim/build_linux/wifi_hwsim.elf && \
    sleep 2 && iw dev wlan0 station dump && iw dev wlan1 link"
```

To run the integration check, which also kills hostapd behind the wrapper's
back to exercise the AP liveness monitor, use its driver:

```console
$ ./scripts/dev.py wifi \
    "python3 components/simulator/exe/wifi_hwsim/test.py"
```

The test cleans hostapd, wpa_supplicant, and the scratch directory before
each mode. Normal mode must exit 0 with `radio up`; death mode must abort
with `SoftAP stopped unexpectedly`. The virtual radios may make the host
network manager offer the test AP; that is expected and needs no connection.

The same backend runs the full simulator as `donny_hwsim`, the HWSIM
variant of `donny`. On a real-Linux host (Linux Mint), running
`python3 scripts/donny.py` outside a container spawns it in the
profiled `donny-wifi` compose service, which mirrors the `wifi`
service above. Configure mode then serves its page at
`http://localhost:8080`. Caveats:

- Stop the long-running `dev` container first (`./scripts/dev.py
  down`): host networking binds the host's port 8080 directly, which
  collides with the `dev` service's published port.
- WSL under Docker Desktop is unsupported: its containers run in a
  cloned network namespace where the hwsim radios are invisible, and
  `donny.py` refuses to start there.
- The virtual AP broadcasts the fixed simulator credentials
  `STASSID` / `STAPASSWORD`, so those are the values to type into the
  station fields. No association to a real router ever happens; only
  the page's IP traffic (NTP, destination) leaves via the host
  network.

### Debugging the firmware (JTAG)

The board has two USB ports, and they do different jobs:

- the **console** port is the USB-UART bridge wired to UART0. `flash`,
  `monitor`, and esptool use it. It enumerates as `/dev/ttyUSB*` or
  `/dev/ttyACM*`, depending on the bridge chip. Set `ESP32_PORT` to it when
  autodetection could pick the other port; `dev.py` passes it to `idf.py`
  as `-p`.
- the **debug** port is the ESP32-S3's own USB-Serial/JTAG peripheral
  (`303a:1001`). It appears under `/dev/serial/by-id` as
  `usb-Espressif_USB_JTAG_serial_debug_unit_<serial>-if00`. OpenOCD claims
  the USB device itself, selecting it by that USB serial.

`debug` finds the debug device, prints the `ESP32_DEBUG_PORT` value it uses,
builds or flashes the project, then opens a session:

```console
$ ./scripts/dev.py debug mcgowan                     # flash, then gdb at app_main
$ ./scripts/dev.py debug --no-flash mcgowan          # debug what is on the board
$ ./scripts/dev.py debug --build --no-flash mcgowan  # rebuild, then debug
$ ./scripts/dev.py debug --server mcgowan            # leave OpenOCD for an IDE
```

- The directory defaults to the current one and must name exactly one
  ESP-IDF project; a parent with several is reported with the candidates
  instead of guessed. `linux` projects are never candidates.
- `--build/--no-build` and `--flash/--no-flash` are last-one-wins. Flashing
  but not building is the default, so the session matches the board.
- Flash uses `ESP32_PORT` when set and the debug tty otherwise, which is
  always unambiguous.
- `ESP32_DEBUG_PORT` accepts the tty path (`/dev/ttyACM0`), the
  `/dev/serial/by-id` name, or the USB serial. A single plugged-in device
  is detected; none or several are errors that list what was found.
- Ctrl+C in interactive gdb interrupts the target. Quitting gdb stops
  OpenOCD; there is no daemon left behind.
- A debug session that is still running is reported before the USB device
  is touched. A busy-port failure from `flash`, `monitor`, or `debug` also
  says how to end the holder: `quit` in gdb, Ctrl+] in `monitor`, or Ctrl+C
  in `debug --server`.

#### IDE attach contract

`debug --server` leaves OpenOCD serving with the target stopped at
`app_main`. An IDE configuration only needs these values:

| Setting    | Value |
| ---------- | ----- |
| gdb server | `localhost:3333` |
| ELF        | `<project>/build_esp32s3/<project>.elf`, e.g. `mcgowan/build_esp32s3/mcgowan.elf` |
| target     | halted at `app_main`, ready to continue |

Start the server with `./scripts/dev.py debug --server <project>` and do not
launch a second OpenOCD from the IDE: only one process can drive the USB
device, and the session ends when the server command is stopped with
Ctrl+C. Run it **inside the container the IDE is attached to** — CLion's
built-in terminal or `./scripts/dev.py ssh` — because port 3333 is bound in
that container's network namespace. Started from the host, `debug --server`
runs in a separate, ephemeral `compose run` container, and the IDE's
`localhost:3333` would not reach it.

The shared attach configurations in [CLion.md](CLion.md) and
[VSCode.md](VSCode.md) use these values.

### Updating or publishing the dev image

The `Dockerfile` is kept so the image can still be rebuilt, but a rebuild
is **not** part of the normal workflow. When the `Dockerfile` changes (or the
base ESP-IDF image moves), publish a new image under a **new** date-stamped tag
— never move an existing tag, since CI and every developer pin it:

```console
# 1. Build locally from the committed Dockerfile. The context is `docker/`,
#    the same as compose's `build.context: .`; the repo root has no Dockerfile.
$ docker build \
    --build-arg UID=1000 --build-arg GID=1000 --build-arg DIALOUT_GID=20 \
    -t marcpawl/esp-idf:YYYYMMDD -f docker/Dockerfile docker

# 2. Sanity-check it (build, tests, format and Python style in the container).
$ docker run --rm -v "$PWD:/project" -w /project marcpawl/esp-idf:YYYYMMDD \
    bash -lc 'python3 -m pycodestyle --version && ./scripts/dev.py build'

# 3. Publish, then bump the tag in exactly two places:
#      docker/docker-compose.yml  (image: ...)
#      scripts/dev.py             (DEV_IMAGE)
$ docker push marcpawl/esp-idf:YYYYMMDD
```

> **Pushing is a host command, outside the container.** It needs your Docker
> Hub credentials, which live on the host — do not run `docker push` from
> inside `./scripts/dev.py shell` or an AI agent.

`scripts/test_dev.py` asserts that `DEV_IMAGE` and the compose `image:` agree,
so `./scripts/dev.py self-check` catches a half-done bump.

To try a Dockerfile change without touching the pinned image, build it under a
throwaway tag and run it directly with the compose service's mounts:

```console
$ ./scripts/dev.py image            # docker build -f docker/Dockerfile -t esp32-sensors-dev:local docker
$ docker run --rm -it --init -v "$PWD:/project" -v /dev:/dev \
    -u "$(id -u):$(id -g)" --group-add "$(getent group dialout | cut -d: -f3)" \
    esp32-sensors-dev:local bash -l
```

(`docker compose build` also works, but it overwrites the locally cached copy
of the pinned tag. Run `docker compose pull` afterwards to restore it.)

## Google Sheets receiver

The firmware posts its readings to a Google Sheet through an Apps Script web
app. The contract — sheet layout, the POST body, and what the script does with
a batch — is [spreadsheet.md](spreadsheet.md); this section is only how to
deploy it. The script source lives in `spreadsheet/` and is deployed with
`clasp`, which the dev image carries.

### One-time setup

1. **Cloud project.** In <https://console.cloud.google.com/> create a project
   and enable the **Apps Script API** there.
2. **Consent screen.** *Google Auth Platform → Branding* (app name and your
   email), then *Audience*: user type **External**, publishing status
   **Testing**, and your own address under **Test users**. Without the test
   user every authorisation attempt ends in `Error 403: access_denied`. Leaving
   the app-domain and scope sections empty is fine for Testing.
3. **OAuth client.** *Clients → Create client → Desktop app*, then download the
   JSON to `spreadsheet/oauth-client.json`. The file is git-ignored: it is a
   real credential, and the client is yours, not the repository's.
4. **Per-user switch.** Open <https://script.google.com/home/usersettings> and
   set **Google Apps Script API** to *On*. This is separate from step 1, and
   `clasp` fails with "User has not enabled the Apps Script API" until it is
   on.
5. **The sheet.** Create it, set **File → Settings → Time zone** to UTC, then
   **Extensions → Apps Script**. The project ID is the token in the editor URL,
   `script.google.com/home/projects/<id>/edit`.

### Deploying

```console
$ ./scripts/dev.py update spreadsheet login
$ ./scripts/dev.py update spreadsheet actions <project-id>
```

`login` runs the copy-and-paste OAuth flow, because the container has no
forwarded port: open the printed URL, approve, and paste the code back. The
token is kept in `~/.cache/esp32dev/clasprc.json`, outside the repository, and
`docker-compose.yml` mounts it into the container.

`actions` pushes `spreadsheet/`, then points the project's web-app deployment
at the new version and prints the GET and POST URLs. It updates the
**existing** deployment rather than creating a new one, so the `/exec` URL
never changes and
the firmware's configured URL keeps working across deploys. The first run
creates the deployment; after it, set **Deploy → Manage deployments → Who has
access: Anyone** once, and re-run the command so the connectivity check passes.

`actions` verifies by GETting the deployment and requiring the JSON success
body (`"ok":true`, with or without `latest`). It does not trust the status
code: a deployment answers `302` to `script.googleusercontent.com`, and a
rejected request answers `200` with an HTML page. When the check fails it
names the fix, either the sheet's time zone or the deployment's access
setting.

### Testing the logic

`./scripts/dev.py test-spreadsheet` runs `spreadsheet/test/` under Node's test
runner in the container. It needs no Google account, so it is the check to run
while changing `logic.js`; `qc` includes it.

## CLion

See [CLion.md](CLion.md) on how CLion is supported in the project.

## VS Code

See [VSCode.md](VSCode.md) on how VS Code is supported in the project,
including the host cache that keeps the remote server across container
recreations.
