#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/tools/proof-lib.sh"
OUT=$(mktemp -d "${TMPDIR:-/tmp}/hearth-wayland.XXXXXX")
echo "proof files: $OUT"
build_programs "$OUT/bin" \
    hearthd hearthd.main --release \
    hearth hearth.main --release \
    hearth-cli hearth_cli.main --release
"${HEARTH_CLANG:-clang-19}" -O2 -std=c23 -Wall -Wextra -Werror -I"$ROOT/pkg/call/native/include" \
    "$ROOT/tools/wayland/capture-test.c" "$ROOT/pkg/call/native_screen.c" "$ROOT/pkg/call/native_portal.c" \
    -lxcb -o "$OUT/capture-test"
wgpu=$(ldd "$OUT/bin/hearth" | sed -n 's/.*libwgpu_native.so => \([^ ]*\).*/\1/p')
if [[ -n $wgpu ]]; then cp "$wgpu" "$OUT/bin/libwgpu_native.so"; fi
docker build -q -t hearth-wayland-proof "$ROOT/tools/wayland" >/dev/null
desktop() {
    timeout 240 docker run --rm --init --network none --user "$(id -u):$(id -g)" \
        -v "$OUT:/out" -v "$ROOT/tools/wayland:/proof:ro" -v "$ROOT/tools/proof-lib.sh:/proof-lib.sh:ro" \
        hearth-wayland-proof /proof/desktop.sh "$1"
}
desktop /proof/capture.sh
desktop /proof/app.sh
rm -rf "$OUT/bin" "$OUT/capture-test"
echo "PASS: Wayland screen sharing $OUT"
