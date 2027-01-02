#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cc=${BLOOD_CC:-clang-19}
if ! command -v "$cc" >/dev/null 2>&1; then
    printf '%s\n' "compiler not found: $cc" >&2
    exit 127
fi
if ! command -v xvfb-run >/dev/null 2>&1; then
    printf '%s\n' "xvfb-run not found" >&2
    exit 127
fi
app=""
while [ "$#" -gt 0 ]; do
    case "$1" in
        --app)
            [ "$#" -ge 2 ] || { printf '%s\n' "--app needs a path" >&2; exit 2; }
            app=$2
            shift 2
            ;;
        -h|--help)
            printf '%s\n' "usage: tools/test-icon-linux.sh [--app PATH]"
            exit 0
            ;;
        *)
            printf '%s\n' "usage: tools/test-icon-linux.sh [--app PATH]" >&2
            exit 2
            ;;
    esac
done
tmp=$(mktemp -d "${TMPDIR:-/tmp}/hearth-icon-test.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
"$cc" -std=c23 -Wall -Wextra -Werror \
    "$ROOT/apps/hearth/icon_linux.c" \
    "$ROOT/apps/hearth/icon_linux_test.c" \
    -lxcb -o "$tmp/icon_linux_test"
xvfb-run -a -- "$tmp/icon_linux_test" all
if [ -n "$app" ]; then
    xvfb-run -a sh -c '
        app=$1
        query=$2
        home=$3
        HOME="$home" "$app" >/dev/null 2>&1 &
        pid=$!
        trap "kill $pid 2>/dev/null || true; wait $pid 2>/dev/null || true" EXIT
        i=0
        while [ "$i" -lt 200 ]; do
            if "$query" query "$pid" 2>/dev/null; then exit 0; fi
            i=$((i + 1))
            sleep 0.1
        done
        printf "%s\n" "hearth window never got _NET_WM_ICON" >&2
        exit 1
    ' sh "$app" "$tmp/icon_linux_test" "$tmp/home"
fi
