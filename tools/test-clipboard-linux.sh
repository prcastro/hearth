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
tmp=$(mktemp -d "${TMPDIR:-/tmp}/hearth-clipboard-test.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
sanitize="-fsanitize=address,undefined -fno-sanitize-recover=all"
printf 'int main(void) { return 0; }\n' > "$tmp/probe.c"
if ! "$cc" $sanitize "$tmp/probe.c" -o "$tmp/probe" 2>/dev/null; then
    printf '%s\n' "$cc has no sanitizer runtime; testing without it" >&2
    sanitize=
fi
"$cc" -std=c2x -Wall -Wextra -Werror $sanitize -g -I"$ROOT/apps/hearth" \
    "$ROOT/apps/hearth/clipboard_linux.c" \
    "$ROOT/apps/hearth/clipboard_bmp.c" \
    "$ROOT/apps/hearth/clipboard_linux_test.c" \
    -lxcb -lpthread -o "$tmp/clipboard_linux_test"
xvfb-run -a -s "-screen 0 800x600x24" "$tmp/clipboard_linux_test"
