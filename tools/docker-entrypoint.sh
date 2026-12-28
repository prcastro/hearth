#!/bin/sh
set -eu

if [ "$(id -u)" -eq 0 ]; then
    chown 65532:65532 "$HEARTH_DATA_DIR"
    exec setpriv --reuid=65532 --regid=65532 --clear-groups --no-new-privs /hearthd "$@"
fi

exec /hearthd "$@"
