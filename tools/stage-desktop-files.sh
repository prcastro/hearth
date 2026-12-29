#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

if [ "$#" -ne 1 ]; then
    printf '%s\n' "usage: tools/stage-desktop-files.sh FOLDER" >&2
    exit 2
fi
stage=$1

mkdir -p "$stage/share/applications" "$stage/share/icons/hicolor/scalable/apps"
cp "$ROOT/tools/hearth.desktop" "$stage/share/applications/hearth.desktop"
cp "$ROOT/tools/install-desktop.sh" "$stage/install-desktop.sh"
chmod 755 "$stage/install-desktop.sh"
for size in 16 24 32 48 64 128 256 512; do
    mkdir -p "$stage/share/icons/hicolor/${size}x${size}/apps"
    cp "$ROOT/assets/icon/hicolor/${size}x${size}/apps/hearth.png" \
        "$stage/share/icons/hicolor/${size}x${size}/apps/hearth.png"
done
cp "$ROOT/assets/icon/hearth.svg" "$stage/share/icons/hicolor/scalable/apps/hearth.svg"
