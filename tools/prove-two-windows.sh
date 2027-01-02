#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/tools/proof-lib.sh"
OUT=$(mktemp -d "${TMPDIR:-/tmp}/hearth-two-windows.XXXXXX")
BIN="$OUT/bin"
echo "proof files: $OUT"
build_programs "$BIN" \
  hearthd hearthd.main --release \
  hearth hearth.main --release \
  hearth-cli hearth_cli.main --release
PORT=$(free_ports 1)
URL="ws://127.0.0.1:$PORT/gateway"
SAVED="$OUT/data/hearth/servers.json"
pids=()
cleanup() {
  kill "${pids[@]}" 2>/dev/null || true
  for ((attempt=0; attempt<30; attempt++)); do
    if [[ -z $(jobs -pr) ]]; then return; fi
    sleep 0.1
  done
  kill -KILL "${pids[@]}" 2>/dev/null || true
}
trap cleanup EXIT
start_display "$OUT/display"
pids+=("$DISPLAY_PID")
export DISPLAY="$DISPLAY_NAME" XDG_DATA_HOME="$OUT/data" XDG_CONFIG_HOME="$OUT/cfg"
mkdir "$OUT"/{server,data,shots}
"$BIN/hearthd" --listen "127.0.0.1:$PORT" --media-port 0 --name Hearth --data-dir "$OUT/server" >"$OUT/server.out" 2>&1 &
pids+=("$!")
sleep 1.5
require_running "$!" "the server" "$OUT"
printf 'password123\n' >"$OUT/pw"
INVITE=$(sed -n 's/^admin invite: //p' "$OUT/server.out")
"$BIN/hearth-cli" "$URL" --password-file "$OUT/pw" register ann "$INVITE" --device Desktop >/dev/null
"$BIN/hearth" "$URL" >"$OUT/first.log" 2>&1 &
pids+=("$!")
for ((attempt=0; attempt<50; attempt++)); do
  if grep -qs '"servers"' "$SAVED"; then break; fi
  sleep 0.2
done
cp "$SAVED" "$OUT/before.json"
"$BIN/hearth" "$URL" >"$OUT/second.log" 2>&1 &
pids+=("$!")
sleep 3.5
only_server() {
  json_field 'servers | select(length == 1)[0].address | values | @json' <"$1"
}
if ! before=$(only_server "$OUT/before.json") || ! after=$(only_server "$SAVED") || [[ $before != "$after" ]]; then
  echo "FAIL the second window changed the saved list" >&2
  exit 1
fi
if ! windows=$(xdotool search --name '^Hearth$') || (($(wc -l <<<"$windows") < 2)); then
  echo "FAIL the second window is not open" >&2
  exit 1
fi
import -window "$(tail -n 1 <<<"$windows")" "$OUT/shots/second-window.png"
echo "PASS two windows keep the saved list $(cat "$SAVED")"
rm -rf "$BIN"
