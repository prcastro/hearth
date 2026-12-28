#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."
work=$(mktemp -d "${TMPDIR:-/tmp}/hearth-test.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
tools/build-gui.sh "$work/fixture" --test-update
if [[ ${1:-} == --manual ]]; then
    python3 tools/test-update.py "$work/fixture" --manual
else
    xvfb-run -a python3 tools/test-update.py "$work/fixture" "$@"
fi
