#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

case "${1:-}" in
    "") ;;
    -h|--help)
        printf '%s\n' "usage: tools/package-linux.sh"
        exit 0
        ;;
    *)
        printf '%s\n' "usage: tools/package-linux.sh" >&2
        exit 2
        ;;
esac

"$ROOT/tools/build.sh" --release

version=${HEARTH_VERSION:-}
if [ -z "$version" ]; then
    version=$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || true)
fi
if [ -z "$version" ]; then
    version=$(date -u +%Y%m%d)
fi
version=$(printf '%s' "$version" | tr -cd 'A-Za-z0-9_.-')
if [ -z "$version" ]; then
    version=dev
fi

case "$(uname -m)" in
    x86_64|amd64) arch=x86_64 ;;
    aarch64|arm64) arch=arm64 ;;
    *) arch=$(uname -m | tr -cd 'A-Za-z0-9_') ;;
esac

stage_parent=$(mktemp -d "${TMPDIR:-/tmp}/hearth-package.XXXXXX")
cleanup() {
    rm -rf "$stage_parent"
}
trap cleanup EXIT HUP INT TERM

stage_name="hearth-$version-linux-$arch"
stage="$stage_parent/$stage_name"
mkdir -p "$stage"

binaries=""
if [ -d "$ROOT/apps" ]; then
    for dir in "$ROOT"/apps/*; do
        [ -d "$dir" ] || continue
        [ -f "$dir/package.blood" ] || continue
        name=${dir##*/}
        if [ -f "$ROOT/bin/$name" ]; then
            cp "$ROOT/bin/$name" "$stage/$name"
            chmod 755 "$stage/$name"
            binaries="$binaries $name"
        fi
    done
fi

if [ -z "$binaries" ]; then
    printf '%s\n' "No release binaries under bin/; nothing to package."
    exit 0
fi

cp "$ROOT/LICENSE" "$stage/"
if [ -f "$ROOT/README.md" ]; then
    cp "$ROOT/README.md" "$stage/README.md"
fi
if [ -f "$ROOT/assets/fonts/NotoEmoji-OFL.txt" ]; then
    cp "$ROOT/assets/fonts/NotoEmoji-OFL.txt" "$stage/NotoEmoji-OFL.txt"
fi
if [ -f "$ROOT/assets/emoji/LICENSE-GRAPHICS.txt" ]; then
    cp "$ROOT/assets/emoji/LICENSE-GRAPHICS.txt" "$stage/Twemoji-LICENSE-GRAPHICS.txt"
fi
if [ -f "$ROOT/assets/emoji/README.md" ]; then
    cp "$ROOT/assets/emoji/README.md" "$stage/Twemoji-README.md"
fi
cp "$ROOT/licenses/Opus-COPYING.txt" "$ROOT/licenses/RNNoise-COPYING.txt" \
    "$ROOT/licenses/libvpx-LICENSE.txt" "$ROOT/licenses/libvpx-PATENTS.txt" "$stage/"
if [ -f "$ROOT/tools/hearth.service" ]; then
    cp "$ROOT/tools/hearth.service" "$stage/hearth.service"
fi
if [ -f "$ROOT/tools/Caddyfile.example" ]; then
    cp "$ROOT/tools/Caddyfile.example" "$stage/Caddyfile.example"
fi
mkdir -p "$stage/share/applications" "$stage/share/icons/hicolor/scalable/apps"
cp "$ROOT/tools/hearth.desktop" "$stage/share/applications/hearth.desktop"
cp "$ROOT/tools/install-desktop.sh" "$stage/install-desktop.sh"
for size in 16 24 32 48 64 128 256 512; do
    mkdir -p "$stage/share/icons/hicolor/${size}x${size}/apps"
    cp "$ROOT/assets/icon/hicolor/${size}x${size}/apps/hearth.png" \
        "$stage/share/icons/hicolor/${size}x${size}/apps/hearth.png"
done
cp "$ROOT/assets/icon/hearth.svg" "$stage/share/icons/hicolor/scalable/apps/hearth.svg"

if command -v sha256sum >/dev/null 2>&1; then
    (cd "$stage" && sha256sum $binaries > SHA256SUMS)
elif command -v shasum >/dev/null 2>&1; then
    (cd "$stage" && shasum -a 256 $binaries > SHA256SUMS)
fi

mkdir -p "$ROOT/bin"
archive="$ROOT/bin/$stage_name.tar.gz"
tar -czf "$archive" -C "$stage_parent" "$stage_name"
printf '%s\n' "$archive"
