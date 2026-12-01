#!/usr/bin/env bash
# Entrypoint for the opt-in `wifi` compose service.
#
# The service starts as root because the drop needs CAP_SETUID/CAP_SETGID and
# the `cap_add` capabilities, which Docker grants only to root, and
# mac80211_hwsim needs NET_ADMIN, NET_RAW and SYS_MODULE. Running every command
# as root would leave root-owned files in the bind-mounted work tree, so this
# wrapper keeps exactly those capabilities and drops to the owner of /project
# before the image's entrypoint runs.
set -euo pipefail

# An explicit `--user` override has already made the choice; do not try to
# drop further (and do not assume the capability set is present).
if [ "$(id -u)" -ne 0 ]; then
    exec /opt/esp/entrypoint.sh "$@"
fi

target_uid="$(stat -c '%u' /project)"
target_gid="$(stat -c '%g' /project)"

# HOME must be writable by the target user. /home/dev belongs to the image's
# uid 1000; any other host uid falls back to /tmp, matching scripts/dev.py.
if [ -d /home/dev ] && [ "$(stat -c '%u' /home/dev)" = "$target_uid" ]; then
    export HOME=/home/dev
else
    export HOME=/tmp
    export CCACHE_DIR=/tmp/.cache/ccache
fi

# Keep the prompt readable (`dev@devwifi`) when the uid has a passwd entry.
target_name="$(id -nu "$target_uid" 2>/dev/null || true)"
if [ -n "$target_name" ]; then
    export USER="$target_name"
    export LOGNAME="$target_name"
fi

# --clear-groups drops the root supplementary groups; the hwsim flow needs
# the capabilities, not group membership.
exec setpriv \
    --reuid="$target_uid" --regid="$target_gid" --clear-groups \
    --inh-caps=+net_admin,+net_raw,+sys_module \
    --ambient-caps=+net_admin,+net_raw,+sys_module \
    -- /opt/esp/entrypoint.sh "$@"
