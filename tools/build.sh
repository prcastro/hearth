#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

usage() {
    printf '%s\n' "usage: [HEARTH_AUTO_UPDATE=0|1] [HEARTH_VERSION=vX.Y.Z] tools/build.sh [--release | --dev]"
}

mode=release
if [ "$#" -gt 1 ]; then
    usage >&2
    exit 2
fi
case "${1:-}" in
    "") ;;
    --release) mode=release ;;
    --dev) mode=dev ;;
    -h|--help) usage; exit 0 ;;
    *) usage >&2; exit 2 ;;
esac

if ! command -v blood >/dev/null 2>&1; then
    if [ -x "${HOME:-}/.blood/toolchains/v0.0.25/blood" ]; then
        PATH="${HOME}/.blood/toolchains/v0.0.25:$PATH"
        export PATH
    else
        printf '%s\n' "blood not found; export PATH=\"\$HOME/.blood/toolchains/v0.0.25:\$PATH\"" >&2
        exit 127
    fi
fi

if [ -z "${BLOOD_CC:-}" ] && [ -f "$ROOT/tools/cc" ]; then
    BLOOD_CC="$ROOT/tools/cc"
    export BLOOD_CC
fi

if [ "$mode" = dev ]; then
    "$ROOT/tools/audio-libs.sh" linux
fi

build_one() {
    dir=$1
    name=${dir##*/}
    entry=$(sed -n 's/.*entry:[[:space:]]*"\([^"]*\)".*/\1/p' "$dir/package.blood" | sed -n '1p')
    if [ -z "$entry" ]; then
        namespace=$(printf '%s' "$name" | tr '-' '_')
        entry="$namespace.main"
    fi
    if [ "$mode" = dev ]; then
        out="$ROOT/bin/$name-dev"
        flag=--dev
    else
        out="$ROOT/bin/$name"
        flag=--release
    fi
    mkdir -p "$ROOT/bin"
    printf '%s\n' "building $name ($entry, $mode) -> ${out#"$ROOT"/}"
    if [ "$name" = hearth ] && [ "$mode" = release ]; then
        "$ROOT/tools/build-gui.sh" "$out"
    else
        (cd "$ROOT" && blood build "$entry" "$flag" -o "$out")
    fi
}

found=0
if [ -d "$ROOT/apps" ]; then
    for dir in "$ROOT"/apps/*; do
        [ -d "$dir" ] || continue
        [ -f "$dir/package.blood" ] || continue
        found=1
        build_one "$dir"
    done
fi

if [ "$found" -eq 0 ]; then
    printf '%s\n' "No apps found under apps/; nothing to build."
fi
