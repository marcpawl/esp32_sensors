# syntax=docker/dockerfile:1

# ESP32 Solar-Powered Thermometer Logger — development container.
#
# NOTE: this image is normally NOT built. `docker-compose.yml` pins the
# prebuilt, published image `marcpawl/esp-idf:20261207`, and both developers
# and CI pull it. Build this Dockerfile only when changing it, then publish the
# result under a NEW date-stamped tag (see Developer.md).
#
# Extends the official Espressif ESP-IDF image (v6.1) with a non-root user that
# maps to the host UID/GID so that (a) files created by the build are owned by
# the host user, and (b) the serial `dialout` group grants access to the ESP32
# USB device for `idf.py flash monitor`.
#
# That non-root user is uid/gid 1000. The container itself is run as the
# *calling* user (`scripts/dev.py` passes `--user "$(id -u):$(id -g)"`), so a
# host user with a different uid still gets build artifacts it owns; for such a
# uid `dev.py` also pins HOME/CCACHE_DIR, because it has no passwd entry here.
# The UID/GID args below therefore only affect the (rare) rebuild.
#
# The base image ships an existing user `ubuntu` (UID/GID 1000) that is already
# a member of `dialout`. We reuse it when it matches the requested UID/GID, and
# fall back to creating a user otherwise, so the build works for any host.
#
# The container is intentionally kept close to the upstream image so the
# ESP-IDF toolchain, Python venv, and env vars ($IDF_PATH, $PATH) keep working
# out of the box. Add project-specific tooling in the marked section below.
#
# Project tooling added on top of the base image:
#   - GitHub CLI (`gh`) from GitHub's official apt repository.
#   - PyGithub (`import github`) in the ESP-IDF Python venv.
#   - esp-clang, providing `clang-format` / `clang-tidy`.
#   - pycodestyle (pinned) for the Python style check.
#   - `dev.py` on PATH (`/project/scripts`) for interactive login shells.

FROM espressif/idf:release-v6.1

# Host user that the container user should map to. Override at build time with:
#   docker build --build-arg UID=$(id -u) --build-arg GID=$(id -g) .
ARG UID=1000
ARG GID=1000
ARG USERNAME=dev
# GID of the host `dialout` group; serial devices (/dev/ttyUSB*, /dev/ttyACM*)
# are typically owned by this group on Linux. Check with: getent group dialout
ARG DIALOUT_GID=20

USER root

# ---------------------------------------------------------------------------
# Base system packages (apt).
# Note: the ESP-IDF image is Ubuntu-based and already includes the toolchain,
# CMake, Ninja, Git, and Python. Add extra apt packages here as needed.
# ---------------------------------------------------------------------------
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        udev \
        usbutils \
        picocom \
        socat \
        ca-certificates \
        curl \
        vim \
        # gdb attaches to the linux-target simulator from inside the container;
        # docker-compose.yml grants SYS_PTRACE for that.
        gdb \
        netcat-openbsd screen \
        psmisc \
        # Wireless tools for the opt-in `wifi` compose service. They run a
        # mac80211_hwsim AP with hostapd and a station with wpa_supplicant;
        # the normal `dev` service never uses them.
        hostapd \
        wpasupplicant \
        iw \
        iproute2 \
        dnsmasq \
        kmod \
        # libbsd is required by the ESP-IDF `linux` target (host unit tests);
        # the IDF build emits a warning / link error without it.
        libbsd-dev \
        # System python3 is also usable inside the container.
        python3-pip \
        # SSH server for `scripts/dev.py ssh` (see the SSH section below).
        openssh-server \
    && rm -rf /var/lib/apt/lists/*

# ---------------------------------------------------------------------------
# PyGithub (`import github`): Python wrapper over the GitHub REST API.
#
# Installed into the ESP-IDF venv, because `python3` on PATH inside the
# container IS that venv, and it is created with
# `include-system-site-packages = false` — so an apt package or anything in
# /usr/lib/python3/dist-packages would not be importable.
#
# The venv interpreter is used directly (rather than sourcing export.sh, which
# needs a bash login context). Its name follows the image's IDF version and
# Python version, e.g. /opt/esp/python_env/idf6.1_py3.12_env.
RUN PYTHON="$(ls -d "${IDF_PATH%/idf}"/python_env/idf*_py*/bin/python | head -n 1)" \
    && test -x "$PYTHON" \
    && "$PYTHON" -m pip install --no-cache-dir PyGithub \
    && "$PYTHON" -c "from github import Github; import importlib.metadata as m; print('PyGithub', m.version('PyGithub'))"

# ---------------------------------------------------------------------------
# GitHub CLI (`gh`), installed from GitHub's official apt repository.
# https://github.com/cli/cli/blob/trunk/docs/install_linux.md
# Adds /usr/bin/gh for authenticated repository work from inside the container
# (e.g. `gh pr create`, `gh release create`).
#
# `gh` is an API client, not a git transport: it accepts no SSH key, so the
# host's `~/.ssh` does not log it in. Its credentials are an OAuth token or a
# PAT, supplied either by the host's `~/.config/gh` (bind-mounted by
# docker-compose.yml) or by passing GH_TOKEN/GITHUB_TOKEN through the
# environment, which takes precedence and works even when the host keeps its
# token in a desktop keyring the container cannot reach. Nothing is baked into
# this image: `auth login` is per-user, so the token lives in the bind-mounted
# home.
# ---------------------------------------------------------------------------
RUN mkdir -p -m 755 /etc/apt/keyrings \
    && curl -fsSL https://cli.github.com/packages/githubcli-archive-keyring.gpg \
        -o /etc/apt/keyrings/githubcli-archive-keyring.gpg \
    && chmod go+r /etc/apt/keyrings/githubcli-archive-keyring.gpg \
    && echo "deb [arch=$(dpkg --print-architecture) signed-by=/etc/apt/keyrings/githubcli-archive-keyring.gpg] https://cli.github.com/packages stable main" \
        > /etc/apt/sources.list.d/github-cli.list \
    && apt-get update \
    && apt-get install -y --no-install-recommends gh \
    && rm -rf /var/lib/apt/lists/* \
    && gh --version

# ---------------------------------------------------------------------------
# esp-clang: the Espressif-maintained LLVM toolchain, which ships the
# `clang-format` / `clang-tidy` binaries used by the pre-commit hook
# (.githooks/pre-commit) and scripts/dev.py.
#
# It is *not* installed by `install.sh` (its tools.json entry is
# "install": "on_request"), so it must be requested explicitly. Installing it
# here also adds `.../esp-clang/bin` to PATH via $IDF_PATH/export.sh, so
# `clang-format` / `clang-tidy` resolve to the Espressif build.
#
# This pins the version to whatever the current ESP-IDF release manages
# (v6.1 -> esp-21.1.3_20260408), keeping formatting reproducible and identical
# to what the IDF toolchain ships. To use a different release, change the
# ESP-IDF base image (the version comes from tools.json).
# ---------------------------------------------------------------------------
RUN cd $IDF_PATH && \
    . "$IDF_PATH/export.sh" && \
      /opt/esp/idf/tools/idf_tools.py --non-interactive  install-python-env && \
     "$IDF_PATH/tools/idf_tools.py" --non-interactive install \
          esp-clang

# ---------------------------------------------------------------------------
# pycodestyle: PEP 8 checker for this repository's Python, driven by
# `scripts/dev.py pycodestyle` (the first gate in the pre-commit hook, and a CI
# step). It covers `scripts/dev.py`, `scripts/test_dev.py`, and
# `.githooks/pre-commit` — the last is Python despite its missing `.py` suffix,
# so it is checked by shebang, not by extension.
#
# Installed into the ESP-IDF venv for the same reason as PyGithub: `python3` on
# PATH inside the container IS that venv, and the venv is created with
# `include-system-site-packages = false`, so a system-wide install would not be
# importable. `python3 -m pycodestyle` is how `dev.py` invokes it.
#
# The version is pinned so a rebuild cannot silently change the rules being
# enforced, and the install is self-checking: the final `--version` fails the
# build rather than deferring a broken install to the first lint run.
#
# Deliberately the LAST tooling layer. Everything above is cached, and the
# layers that follow are a few hundred kilobytes, so placing this here costs a
# trivial rebuild; sitting next to PyGithub would invalidate the ~3 GB
# esp-clang layer above it.
#
# Defaults are used (no setup.cfg): pycodestyle's PEP 8 rule set, with its
# 79-column limit.
# ---------------------------------------------------------------------------
ARG PYCODESTYLE_VERSION=2.15.0
RUN PYTHON="$(ls -d "${IDF_PATH%/idf}"/python_env/idf*_py*/bin/python | head -n 1)" \
    && test -x "$PYTHON" \
    && "$PYTHON" -m pip install --no-cache-dir \
        "pycodestyle==${PYCODESTYLE_VERSION}" \
    && "$PYTHON" -m pycodestyle --version \
    && test "$("$PYTHON" -m pycodestyle --version)" = "${PYCODESTYLE_VERSION}"

# ---------------------------------------------------------------------------
# Node.js 20 and `@google/clasp`, which deploys the spreadsheet receiver's
# Apps Script (`scripts/dev.py update spreadsheet ...`) and runs its pure-logic
# tests with the built-in `node --test` runner.
#
# Node comes from NodeSource, not the base image's apt: Ubuntu 22.04 ships
# Node 12, which has no usable `node --test`, and clasp requires 20 or newer.
# The major is an argument so the version requirement is stated once; the
# build fails if the installed Node is older rather than deferring the fault
# to the first test run.
#
# `clasp` is pinned exactly for the same reason as pycodestyle: a rebuild must
# not silently change deploy behaviour. The npm cache is discarded in the same
# layer, since nothing later can reuse it, and `clasp --version` is the
# self-check that a broken global install fails the build.
#
# This sits after the esp-clang layer: Node changes must not invalidate that
# ~3 GB layer, and the handful of layers below it are trivial.
# ---------------------------------------------------------------------------
ARG NODE_MAJOR=20
ARG CLASP_VERSION=3.4.1
RUN curl -fsSL "https://deb.nodesource.com/setup_${NODE_MAJOR}.x" | bash - \
    && apt-get install -y --no-install-recommends nodejs \
    && rm -rf /var/lib/apt/lists/* \
    && test "$(node -p 'process.versions.node.split(".")[0]')" \
        -ge "${NODE_MAJOR}" \
    && npm install --global --no-fund --no-audit \
        "@google/clasp@${CLASP_VERSION}" \
    && npm cache clean --force \
    && node --version \
    && clasp --version

# Ensure a `dialout` group exists with the requested GID (create/skip safely).
RUN getent group "${DIALOUT_GID}" >/dev/null 2>&1 \
    || groupadd --gid "${DIALOUT_GID}" dialout

# Create or reuse the container user so its UID/GID match the host.
# - If UID+GID 1000 already map to the stock `ubuntu` user, rename it to
#   ${USERNAME} so paths/home dir are consistent.
# - Otherwise create a fresh user with the requested IDs.
RUN if getent passwd "${UID}" >/dev/null 2>&1; then \
        existing="$(getent passwd "${UID}" | cut -d: -f1)"; \
        if [ "$existing" != "${USERNAME}" ]; then \
            usermod --login "${USERNAME}" --home "/home/${USERNAME}" \
                --move-home "$existing"; \
        fi; \
    else \
        useradd --uid "${UID}" --create-home --shell /bin/bash "${USERNAME}"; \
    fi \
    # Align the primary group / home ownership with the requested GID.
    && if getent group "${GID}" >/dev/null 2>&1; then \
        usermod --gid "${GID}" "${USERNAME}"; \
    fi \
    # Guarantee membership in the serial-relevant groups.
    && for g in "${DIALOUT_GID}" plugdev; do \
        getent group "$g" >/dev/null && usermod -aG "$g" "${USERNAME}"; \
    done \
    && mkdir -p "/home/${USERNAME}/.cache" "/home/${USERNAME}/.espressif" \
        "/home/${USERNAME}/.commandhistory" \
    && chown -R "${UID}:${GID}" "/home/${USERNAME}" \
    # Source the IDF environment for every interactive login shell.
    && echo "ESP_IDF_EXPORT_DEBUG=1" >> "/home/${USERNAME}/.bashrc" \
    && printf 'source %s/export.sh\n' "${IDF_PATH}" >> "/home/${USERNAME}/.bashrc" \
    # Put `dev.py` on PATH for every uid and for non-interactive shells too.
    # A PATH entry names the *directory* holding the script, not the file: it
    # is searched for a program name, so `/project/scripts/dev.py` would never
    # resolve. `/etc/profile.d` is read by any login shell (`dev.py shell`
    # runs `bash -l -c`), `.bashrc` by a non-login interactive `bash`; both
    # source one script so the entry is not added twice.
    && printf '%s\n' \
        'case ":${PATH}:" in' \
        '    *:/project/scripts:*) ;;' \
        '    *) export PATH=/project/scripts:"${PATH}" ;;' \
        'esac' \
        > /etc/profile.d/dev.py-path.sh \
    && chmod 0644 /etc/profile.d/dev.py-path.sh \
    && printf 'source /etc/profile.d/dev.py-path.sh\n' \
        >> "/home/${USERNAME}/.bashrc"

# ---------------------------------------------------------------------------
# SSH server: lets `scripts/dev.py ssh` connect from the host into a running
# dev container.
#
# `sshd` runs as the container user (never root) on the unprivileged port 2222,
# and authenticates with public keys only. Those are the host's own keys: the
# existing read-only `~/.ssh` bind mount (see docker-compose.yml) already puts
# `authorized_keys` and the `id_*.pub` files where sshd reads them, so nothing
# is copied into the image and there is no separate key to manage.
#
# The host key is generated here, so it is identical for every container from
# this image and `known_hosts` entries stay stable across restarts. It is not a
# secret: clients authenticate with the developer's key, and compose publishes
# the listener on the host's loopback interface only.
#
# The entrypoint starts sshd in the background and then runs the image's
# original entrypoint, so `docker compose run` keeps sourcing the ESP-IDF
# environment exactly as before.
# ---------------------------------------------------------------------------
RUN ssh-keygen -q -t ed25519 -N "" -f /etc/ssh/dev_host_ed25519_key \
    && chown "${UID}:${GID}" /etc/ssh/dev_host_ed25519_key \
    && chmod 0600 /etc/ssh/dev_host_ed25519_key \
    && printf '%s\n' \
        'Port 2222' \
        'ListenAddress 0.0.0.0' \
        'HostKey /etc/ssh/dev_host_ed25519_key' \
        'PidFile /tmp/dev-sshd.pid' \
        'AuthorizedKeysFile /home/dev/.ssh/authorized_keys /home/dev/.ssh/id_ed25519.pub /home/dev/.ssh/id_ecdsa.pub /home/dev/.ssh/id_rsa.pub' \
        'PubkeyAuthentication yes' \
        'PasswordAuthentication no' \
        'KbdInteractiveAuthentication no' \
        'PermitEmptyPasswords no' \
        'PermitRootLogin no' \
        'UsePAM no' \
        'StrictModes no' \
        'PrintMotd no' \
        'Subsystem sftp internal-sftp' \
        > /etc/ssh/dev_sshd_config \
    && printf '%s\n' \
        '#!/bin/sh' \
        'set -eu' \
        'exec /usr/sbin/sshd -D -e -f /etc/ssh/dev_sshd_config' \
        > /usr/local/bin/dev-ssh-server \
    && chmod 0755 /usr/local/bin/dev-ssh-server \
    && printf '%s\n' \
        '#!/bin/sh' \
        'set -eu' \
        '# Start sshd in the background when this user can read its host key.' \
        '# The foreground command is unchanged, so the container behaves' \
        '# exactly as it did before (and ephemeral `run --rm` containers simply' \
        '# carry an unused server).' \
        'if [ -r /etc/ssh/dev_host_ed25519_key ]; then' \
        '    /usr/local/bin/dev-ssh-server >/tmp/dev-sshd.log 2>&1 &' \
        'fi' \
        'exec /opt/esp/entrypoint.sh "$@"' \
        > /usr/local/bin/dev-container-entrypoint \
    && chmod 0755 /usr/local/bin/dev-container-entrypoint

# ---------------------------------------------------------------------------
# SSH key and GitHub CLI (`gh`) mount points, shared with the host.
#
# `docker-compose.yml` bind-mounts the host's `~/.ssh` and `~/.config/gh` here
# so the host and the container see the same files: `git push` authenticates
# with the host's SSH keys under $HOME/.ssh, and `gh` reads its logged-in
# account from $HOME/.config/gh. (gh accepts no SSH key for its own commands
# — they call the REST API, which needs a token — so its state is separate
# from `~/.ssh`; see the GH_TOKEN passthrough in docker-compose.yml.)
#
# A bind mount needs its destination to exist; Docker would otherwise create it
# as root (and the mount would hide it), and the tool running without the mount
# would have to invent it. Creating it up front, owned by the container user,
# makes both paths work.
#
# Two locations, because the container's HOME depends on the uid it runs as
# (see scripts/dev.py): uid 1000 keeps /home/dev, any other uid is given
# HOME=/tmp so tools like ccache find a writable home. `ssh` reads from
# $HOME, so both are mount points in compose.
#
# `~/.ssh` is mounted READ-ONLY, so its permissions are the host's — SSH
# requires the private key to be 0600 and the directory 0700 or it refuses to
# use them, and a `.ssh` directory owned by another uid would fail. That is
# exactly why the container must run as the host uid (see scripts/dev.py).
#
# The directory is 0700 here as well, so `ssh` is happy when the mount is
# absent (then there is simply no key, and `git push` fails loudly).
#
# `~/.config/gh` needs no 0700: unlike ssh, `gh` does not refuse to run when
# the directory's mode or owner is "wrong", and `gh auth login` must be able to
# write there when the mount is absent. (Its `hosts.yml` does hold a token when
# `gh` stored one there, which is the same secret the mounted host copy already
# carries — see the read/write mount in docker-compose.yml.)
# ---------------------------------------------------------------------------
RUN mkdir -p /tmp/.config/gh \
    # `/tmp/.config/gh` is world-writable + sticky, like /tmp itself, so
    # any uid may use it when the host config is not mounted. Left at the 0700
    # owned by uid 1000 that `install -d` below would give it, every other uid
    # would fail with EACCES ("failed to read configuration") instead of simply
    # starting unauthenticated, and that is the useful behaviour for the many
    # runs that have no `gh` login to share (CI, a bare `docker run`, a host
    # that never logged in).
    && chmod 1777 /tmp/.config/gh \
    # `$HOME/.config` itself must belong to the container user. CLion's remote
    # backend is installed by the Toolbox agent as that user, and the agent
    # creates `$HOME/.config/JetBrains`; a root-owned parent fails the install
    # with "failed to create directory: /home/dev/.config/JetBrains".
    # `install -d` applies `-o`/`-g`/`-m` to the final directory only, so it
    # creates `.../.config` as root when asked for `.../.config/gh` — create
    # the parent explicitly instead.
    #
    # `/tmp/.config` is that same directory for any uid but the image's 1000
    # (`scripts/dev.py` pins HOME=/tmp for those), so it is world-writable +
    # sticky like /tmp itself and each uid can create its own `JetBrains` state.
    #
    # The remaining mount points belong to the container user. `install -d`
    # creates them with SSH's required 0700 (a loose mode or a foreign owner
    # makes ssh refuse the key), for both possible HOMEs.
    && install -d -m 755 -o "${UID}" -g "${GID}" \
        "/home/${USERNAME}/.config" \
    && install -d -m 1777 /tmp/.config \
    && install -d -m 700 -o "${UID}" -g "${GID}" \
        "/home/${USERNAME}/.ssh" /tmp/.ssh \
        "/home/${USERNAME}/.config/gh"


# Persist bash history across container restarts (volume-mounted in compose).
RUN SNIPPET="export PROMPT_COMMAND='history -a' && export HISTFILE=/home/${USERNAME}/.commandhistory/.bash_history" \
    && echo "${SNIPPET}" >> "/home/${USERNAME}/.bashrc" \
    && chown -R "${UID}:${GID}" "/home/${USERNAME}/.commandhistory"

RUN mkdir -p /tmp/esp_idf_activate_dev && chmod 777 /tmp/esp_idf_activate_dev

# Marker for the build guards (each CMakeLists.txt) and `dev.py`'s
# `is_in_container()`. A file, rather than the former
# `ENV DOCKER_IMAGE=esp32_sensors`, because sshd starts sessions without the
# container's environment.
RUN touch /etc/esp32-sensors-dev-container

USER ${USERNAME}

WORKDIR /project

# Start the SSH server before handing control to the ESP-IDF entrypoint (see
# the SSH section above). An explicit `--entrypoint` still overrides this.
ENTRYPOINT ["/usr/local/bin/dev-container-entrypoint"]
