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
for license in NotoEmoji-OFL.txt GeistMono-OFL.txt Doto-OFL.txt; do
    if [ -f "$ROOT/assets/fonts/$license" ]; then
        cp "$ROOT/assets/fonts/$license" "$stage/$license"
    fi
done
if [ -f "$ROOT/assets/emoji/LICENSE-GRAPHICS.txt" ]; then
    cp "$ROOT/assets/emoji/LICENSE-GRAPHICS.txt" "$stage/Twemoji-LICENSE-GRAPHICS.txt"
fi
if [ -f "$ROOT/assets/emoji/README.md" ]; then
    cp "$ROOT/assets/emoji/README.md" "$stage/Twemoji-README.md"
fi
cp "$ROOT/licenses/Opus-COPYING.txt" "$ROOT/licenses/RNNoise-COPYING.txt" \
    "$ROOT/licenses/libvpx-LICENSE.txt" "$ROOT/licenses/libvpx-PATENTS.txt" \
    "$ROOT/licenses/PipeWire-COPYING.txt" "$stage/"
if [ -f "$ROOT/tools/hearth.service" ]; then
    cp "$ROOT/tools/hearth.service" "$stage/hearth.service"
fi
if [ -f "$ROOT/tools/Caddyfile.example" ]; then
    cp "$ROOT/tools/Caddyfile.example" "$stage/Caddyfile.example"
fi
"$ROOT/tools/stage-desktop-files.sh" "$stage"

if command -v sha256sum >/dev/null 2>&1; then
    (cd "$stage" && sha256sum $binaries > SHA256SUMS)
elif command -v shasum >/dev/null 2>&1; then
    (cd "$stage" && shasum -a 256 $binaries > SHA256SUMS)
fi

mkdir -p "$ROOT/bin"
archive="$ROOT/bin/$stage_name.tar.gz"
tar -czf "$archive" -C "$stage_parent" "$stage_name"
printf '%s\n' "$archive"
