#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/hearth-test.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
tools/build-gui.sh "$work/fixture" --test-update
if ! command -v blood >/dev/null; then
    export PATH="$HOME/.blood/toolchains/v0.0.25:$PATH"
fi
export BLOOD_CC="${BLOOD_CC:-$PWD/tools/cc}"
blood build update_test.main --release -o "$work/test-update"
if [[ ${1:-} == --manual ]]; then
    "$work/test-update" "$work/fixture" --manual
else
    xvfb-run -a "$work/test-update" "$work/fixture" "$@"
fi
