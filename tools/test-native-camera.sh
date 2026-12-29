#!/usr/bin/env bash
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d "${TMPDIR:-/tmp}/hearth-native-camera.XXXXXX")
trap 'rm -rf "$build"' EXIT
"${CC:-clang}" -std=c23 -g -O1 -Wall -Wextra -Wno-unused-function -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$root/tools/test-native-camera.c" -o "$build/test"
"$build/test"
