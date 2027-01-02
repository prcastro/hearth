#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

if ! command -v gdk-pixbuf-thumbnailer >/dev/null 2>&1; then
    printf '%s\n' "gdk-pixbuf-thumbnailer not found" >&2
    exit 127
fi
if ! command -v convert >/dev/null 2>&1; then
    printf '%s\n' "ImageMagick convert not found" >&2
    exit 127
fi

for size in 16 24 32 48 64 128 256 512; do
    dir="$ROOT/assets/icon/hicolor/${size}x${size}/apps"
    mkdir -p "$dir"
    gdk-pixbuf-thumbnailer -s "$size" "$ROOT/assets/icon/hearth.svg" "$dir/hearth.png"
done

convert \
    "$ROOT/assets/icon/hicolor/16x16/apps/hearth.png" \
    "$ROOT/assets/icon/hicolor/24x24/apps/hearth.png" \
    "$ROOT/assets/icon/hicolor/32x32/apps/hearth.png" \
    "$ROOT/assets/icon/hicolor/48x48/apps/hearth.png" \
    "$ROOT/assets/icon/hicolor/64x64/apps/hearth.png" \
    "$ROOT/assets/icon/hicolor/128x128/apps/hearth.png" \
    "$ROOT/assets/icon/hicolor/256x256/apps/hearth.png" \
    "$ROOT/apps/hearth/hearth.ico"
