#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
out=${1:?usage: tools/build-gui.sh OUTPUT [--test-update] [--target TRIPLE]}
shift
fixture=false
camera_test=false
while [[ $# -gt 0 ]]; do
    case "$1" in
        --test-update)
            fixture=true
            shift
            if [[ ${HEARTH_AUTO_UPDATE:-} == 0 ]]; then
                echo 'The loopback fixture requires updates. Unset HEARTH_AUTO_UPDATE.' >&2
                exit 2
            fi
            HEARTH_VERSION=v0.0.1 ;;
        --test-camera)
            camera_test=true
            shift ;;
        *) break ;;
    esac
done
[[ $out == /* ]] || out="$PWD/$out"
cd "$root"
if ! command -v blood >/dev/null; then
    export PATH="$HOME/.blood/toolchains/v0.0.25:$PATH"
fi
export BLOOD_CC="${BLOOD_CC:-$root/tools/cc}"

tag=${HEARTH_VERSION:-$(git describe --exact-match --tags --match 'v[0-9]*' 2>/dev/null || true)}
tag=v${tag#v}
stable='^v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$'
case ${HEARTH_AUTO_UPDATE:-auto} in
    0) tag='' ;;
    1)
        if [[ ! $tag =~ $stable ]]; then
            echo 'HEARTH_AUTO_UPDATE=1 requires a stable tag or HEARTH_VERSION=vMAJOR.MINOR.PATCH' >&2
            exit 2
        fi ;;
    auto) [[ $tag =~ $stable ]] || tag='' ;;
    *) echo 'HEARTH_AUTO_UPDATE must be 0 or 1' >&2; exit 2 ;;
esac

audio_target=linux
if [[ ${1:-} == --target && ${2:-} == *-windows-* ]]; then
    audio_target=windows
fi
tools/audio-libs.sh "$audio_target"

build=$(mktemp -d "${TMPDIR:-/tmp}/hearth-build.XXXXXXXX")
trap 'rm -rf "$build"' EXIT
mkdir "$build/apps"
cp -R workspace.blood package.lock assets pkg "$build/"
cp -R apps/hearth "$build/apps/"
if $camera_test; then
    cp "$root/tools/test-camera.blood" "$build/pkg/call/camera_build.blood"
fi
cd "$build"
if $fixture; then
    echo 'Building the loopback-only desktop update fixture'
    cp "$root/tools/test-update.blood" apps/hearth/update_build.blood
else
    sed -i 's|^pub const DEFAULT_ADDRESS:.*|pub const DEFAULT_ADDRESS: str = "wss://hearth-chat-6rdk9.fly.dev/gateway"|' apps/hearth/door.blood
    if [[ -n $tag ]]; then
        echo "Building the desktop app with updates from $tag"
        sed -i "s/^priv const UPDATE_TAG:.*/priv const UPDATE_TAG: str = \"$tag\"/" apps/hearth/update_build.blood
    else
        echo 'Building the desktop app without auto-update'
    fi
fi
blood build hearth.main --release "$@" -o "$out"
