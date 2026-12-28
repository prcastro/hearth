#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cc=${BLOOD_CC:-clang-19}
if ! command -v "$cc" >/dev/null 2>&1; then
    printf '%s\n' "compiler not found: $cc" >&2
    exit 127
fi
if ! command -v dbus-run-session >/dev/null 2>&1; then
    printf '%s\n' "dbus-run-session not found" >&2
    exit 127
fi
tmp=$(mktemp -d "${TMPDIR:-/tmp}/hearth-notify-test.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
"$cc" -std=c23 -Wall -Wextra -Werror \
    "$ROOT/apps/hearth/notify_linux.c" \
    "$ROOT/apps/hearth/notify_linux_test.c" \
    -ldl -lpthread -lxcb -o "$tmp/notify_linux_test"
dbus-run-session -- "$tmp/notify_linux_test" all
