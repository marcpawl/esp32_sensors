# VS Code

## Connecting

Two VS Code paths reach the same `dev` container:

- **Remote-SSH**: `scripts/dev.py ssh` starts (or reuses) the container and
  publishes sshd on `127.0.0.1:2222`; connect with
  `ssh -p 2222 dev@localhost`.
- **Dev Containers**: `.devcontainer/devcontainer.json` reuses the same compose
  service, image, mounts and user.

Both install the VS Code server into the container's `~/.vscode-server`.
Authentication uses the host's `~/.ssh`; nothing needs to be copied.

## The server cache lives on the host

`~/.vscode-server` is bind-mounted from the host's
`~/.cache/esp32dev/vscode-server`, so it survives `dev.py down` and any new
container. The first container starts with it empty and the client downloads
the server; later containers reuse it.

Consequences:

- Extensions, settings, logs and workspace history persist too, which is what
  makes reconnecting fast.
- The cache grows as VS Code updates, because each version is a separate
  `cli/servers/Stable-<commit>` directory. Delete the host directory to reclaim
  the space; the next connection downloads again, or seed it with
  `vscode-archive`.
- Only the image user is covered (uid 1000, which is the uid of a normal host
  user). A uid whose container `HOME` is `/tmp`, such as a CI runner, keeps an
  ephemeral server, because the cache is private to the host user.

## Seeding the server without the client download

The client's download is about 245 MB and, on a slow link, takes minutes.
`vscode-archive` fills the cache from a tarball that is downloaded once and
kept in `~/Downloads`:

```console
$ ./scripts/dev.py vscode-archive
```

It works like this:

1. It reads the commit, quality and architecture from the `code` (or
   `code-insiders`) CLI on `PATH`.
2. It downloads
   `https://update.code.visualstudio.com/commit:<commit>/server-linux-<arch>/<quality>` to
   `~/Downloads/vscode-server-linux-<arch>-<commit>.tar.gz`, unless that file
   already exists.
3. It extracts the archive to
   `~/.cache/esp32dev/vscode-server/cli/servers/<Quality>-<commit>/server`,
   replacing a previous entry only after checking that the payload names the
   requested commit and contains `bin/code-server`.

Useful options:

- `--force` replaces an entry that already exists, including an incomplete one
  that VS Code would otherwise trust.
- `--commit SHA` and `--quality stable|insider|exploration` seed a server for a
  client that is not installed on the host.

The command is host-only. The cache is a host bind mount, so nothing is copied
into a running container: the files are already there.

## Verifying reuse

The client logs its install decisions to
`~/.vscode-server/.cli.<commit>.log`. After seeding, reconnect and check that
the new log has no download:

```console
$ ./scripts/dev.py shell "grep 'Downloading Visual Studio Code server' ~/.vscode-server/.cli.*.log"
```

No output means the server was reused. A line naming an archive under `/tmp`
means the client downloaded instead: its commit differs from the seeded entry,
so compare `code --version` with the entry's directory name.

## Debugging the firmware

Two checked-in files drive it:

- `.vscode/tasks.json` — **Terminal > Run Task... > Debug server: start
  (container)**. It runs in the integrated terminal, which is inside the dev
  container, flashes `mcgowan`, stops at `app_main`, and serves gdb on
  `localhost:3333`.
- `.vscode/launch.json` — **ESP32-S3 firmware (attach)** in the Run and
  Debug view. It uses `xtensa-esp32s3-elf-gdb`, the ELF at
  `mcgowan/build_esp32s3/mcgowan.elf`, and attaches to that server.

Start the task first, then start the configuration. The debugger is the C/C++
extension (`ms-vscode.cpptools`), which `.vscode/extensions.json` recommends
when the workspace is opened in the container.

Do not launch a second OpenOCD: only one process can drive the USB device.
Stop the task with Ctrl+C to end the session. For another project, change the
directory in the task and the `program` path in `launch.json`; the gdb binary
follows the target. See [Developer.md](Developer.md), "Debugging the firmware
(JTAG)", for port selection, the build/flash flags, and the full contract.

The same code path can be exercised without a client. It must print
`Web UI available at ...` and no download line:

```console
$ docker compose -f docker/docker-compose.yml run --rm \
    --entrypoint /bin/sh dev -c \
    'timeout 25 ~/.vscode-server/code-<commit> serve-web --port 0 \
     --without-connection-token --accept-server-license-terms'
```

## Reset

```console
$ rm -rf ~/.cache/esp32dev/vscode-server
$ ./scripts/dev.py vscode-archive
```

If Docker created the directory as root before `dev.py` did, `vscode-archive`
warns and prints the `sudo chown` command that repairs it.
