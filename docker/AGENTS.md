# The Docker dev environment

The dev container is defined by the committed `docker/Dockerfile` and
`docker/docker-compose.yml`; the image is prebuilt and pulled at the tag
pinned there. Root guidance is in `../AGENTS.md`.

## Image

- The pinned image matches the host toolchain (ESP-IDF v6.1, Xtensa GCC
  15.2.0) and is never moved. Pull it with `./scripts/dev.py pull`; it
  also carries `gdb` for debugging the linux simulator.
- It carries the project tooling on top of ESP-IDF: `gh`, PyGithub,
  esp-clang, pycodestyle, and Node 20 with `@google/clasp` for deploying the
  spreadsheet receiver (see `../doc/spreadsheet.md`).
- Only rebuild when `docker/Dockerfile` changes: publish a **new**
  date-stamped tag, bump the pin in `docker/docker-compose.yml` and in
  `DEV_IMAGE` in `scripts/dev.py`, and update the docs (`doc/Developer.md`).

## Running commands

Use `./scripts/dev.py` (or `docker compose run --rm dev <cmd>`), never
ad-hoc `docker run`. `./scripts/dev.py shell` is preferred: with no
arguments it opens an interactive login shell, with arguments it runs one
command in the container.

The container runs as the caller's UID/GID, so build artifacts need no
chown. It joins `dialout` and `plugdev` for serial access, and `$HOME` is
writable so ccache works.

## Opt-in WiFi container

`./scripts/dev.py wifi [CMD...]` uses the profiled `wifi` service instead of
`dev`. The service starts as root, because Docker grants `NET_ADMIN`,
`NET_RAW`, and `SYS_MODULE` only to root; its `docker/wifi-entrypoint.sh`
then drops to the owner of `/project` with those capabilities ambient. It
shares the host network and mounts the host's `/lib/modules`, so no sudo is
needed and files written in the work tree belong to the host user. That is
host-level privilege: keep the profile opt-in and never use it for normal
builds, CI, or CLion.

The service exists for the `wifi_hwsim` executable. `hal_hwsim` maps the
ESP-IDF WiFi C calls onto two `mac80211_hwsim` radios with `hostapd` and
`wpa_supplicant`, leaving the host's real interface untouched. Its entrypoint
uses the ESP-IDF environment but skips sshd, which would otherwise listen on
the host network. The hostname is `devwifi`: host networking would otherwise
make the container report the host's own name, so the prompt (`dev@devwifi`)
could not be told apart from the host's or from the normal `esp32dev`
container.

The profiled `donny-wifi` service is the same shape for the simulator:
same pinned image, root start through `wifi-entrypoint.sh` with ambient
`NET_ADMIN`/`NET_RAW`/`SYS_MODULE`, host networking, and `/lib/modules`
plus `/sys` read-only mounts, under a distinct hostname (`donnywifi`).
It has no TTY and no published ports, because `scripts/donny.py` in
host mode spawns `donny_hwsim.elf` there over line-JSON pipes and sets
`DONNY_FLASH_FILE` (a passthrough env var) to the container-side flash
path. Host networking binds the host's port 8080 directly, so the
long-running `dev` container must be down while it runs. This is a
real-Linux (Linux Mint) launch only: under WSL/Docker Desktop the
container netns is cloned, the hwsim radios are invisible, and
`donny.py` refuses to start. The profile keeps the privilege out of
`dev`, CI, and CLion, exactly like `wifi`.

## SSH into the container

`./scripts/dev.py ssh [CMD...]` enters the long-running container from
`/project`. The non-obvious parts:

- The image's entrypoint starts sshd as the container user on port 2222;
  compose publishes it on `127.0.0.1` only (`DEV_SSH_PORT` moves the host
  port). The container user is `dev`, not the host user; the hostname is
  `esp32dev`.
- Authentication is public-key only: the host's `~/.ssh` is mounted
  read-only, nothing is generated or copied, and the usual host keys and
  agent are used.
- sshd clears its environment when it starts, so `dev.py ssh` restores
  `IDF_PATH` and `IDF_TOOLS_PATH`. A plain `ssh` relies on
  `docker/esp-idf-profile.sh`, mounted by compose at `/etc/profile.d`.
- The Dev Container reuses the same service and sshd, so `dev.py ssh` can
  enter the container CLion is attached to.

## VS Code server cache

`docker/docker-compose.yml` bind-mounts the host's
`~/.cache/esp32dev/vscode-server` at `/home/dev/.vscode-server`, so Remote-SSH
and the Dev Containers extension reuse the installed server after the
container is recreated instead of downloading it again.

It is a host directory, not a named volume. Docker creates a fresh named
volume's directory as `root:root`, which is why the image pre-creates and
chowns `.commandhistory` and `.espressif`; a bind mount keeps the host user's
ownership without an image change. `dev.py` creates the directory before
starting a container, because Docker would otherwise create a missing bind
source as root. `dev.py vscode-archive` seeds it from a cached tarball; see
`../doc/VSCode.md`.

## clasp credentials

`clasp` keeps its OAuth token in `$HOME/.clasprc.json`. The container is
recreated for every command, so `docker-compose.yml` bind-mounts the host's
`~/.cache/esp32dev/clasprc.json` at `/home/dev/.clasprc.json`.
`scripts/dev.py` creates the host file before starting a container, because
Docker would create a missing bind source as a root-owned directory.

A uid other than 1000 has `HOME=/tmp` (see below), so for those uids the mount
is not used and a login lasts only for that container.

## ccache and non-1000 uids

A bind mount does not translate uids, so the container runs as the calling
user. The image's own user is uid 1000; any other uid (a normal host user,
or GitHub's runner at 1001) has no passwd entry inside the image, so
`$HOME` resolves to `/` and ccache fails with `Permission denied`.
`scripts/dev.py` therefore exports `HOME=/tmp` and
`CCACHE_DIR=/tmp/.cache/ccache` for any uid other than 1000 (uid 1000
keeps `/home/dev`). Keep this in mind for other `$HOME`-caching tools.

## Container-only builds and edits

- The root `CMakeLists.txt` and every subproject refuse to configure
  unless the image's marker `/etc/esp32-sensors-dev-container` exists.
- `sdkconfig` is generated and git-ignored; edit `sdkconfig.defaults`.
- Change the image or mounts in `docker/docker-compose.yml` and
  `docker/Dockerfile`, **not** `devcontainer.json`: the Dev Container
  deliberately inherits the compose service.
