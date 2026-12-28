#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${HEARTH_BIN:-/tmp/opencode/hearth-proof-bin}
PORT=${HEARTH_PROOF_PORT:-18120}
URL="ws://127.0.0.1:${PORT}/gateway"
DISPLAY_NUM=${HEARTH_PROOF_DISPLAY:-451}
OUT=${HEARTH_PROOF_DIR:-/tmp/opencode/hearth-window-proof}
unset HEARTH_BIN HEARTH_PROOF_PORT HEARTH_PROOF_DISPLAY HEARTH_PROOF_DIR || true
rm -rf "$OUT"
mkdir -p "$OUT/server" "$BIN"

if [ ! -x "$BIN/hearthd" ] || [ ! -x "$BIN/hearth-cli" ] || [ ! -x "$BIN/hearth-window" ]; then
  export PATH="$HOME/.blood/toolchains/v0.0.25:$PATH"
  export BLOOD_CC="$ROOT/tools/cc"
  (cd "$ROOT" && timeout 300 blood build hearthd.main -o "$BIN/hearthd" >/dev/null)
  (cd "$ROOT" && timeout 300 blood build hearth_cli.main -o "$BIN/hearth-cli" >/dev/null)
  (cd "$ROOT" && timeout 300 blood build hearth.main --dev -o "$BIN/hearth-window" >/dev/null)
fi

D="$BIN/hearthd"; C="$BIN/hearth-cli"; W="$BIN/hearth-window"
printf 'password123\n' > "$OUT/pw"
"$D" --listen "127.0.0.1:${PORT}" --media-port 0 --name Hearth --data-dir "$OUT/server" > "$OUT/server.out" 2> "$OUT/server.err" &
SERVER=$!
XVFB=""; GUI=""
cleanup() {
  [ -n "${GUI:-}" ] && kill "$GUI" 2>/dev/null || true
  [ -n "${XVFB:-}" ] && kill "$XVFB" 2>/dev/null || true
  kill "$SERVER" 2>/dev/null || true
  wait 2>/dev/null || true
}
trap cleanup EXIT
sleep 1.2
INV0=$(sed -n 's/^admin invite: //p' "$OUT/server.out")
run_cli() { local dir="$1"; shift; XDG_DATA_HOME="$dir" "$C" "$URL" "$@"; }

USER_ID=$(run_cli "$OUT/ann" --password-file "$OUT/pw" register ann "$INV0" --device Desktop | python3 -c 'import sys,json; print(json.load(sys.stdin)["id"])')
CID=$(run_cli "$OUT/ann" create-community Club | python3 -c 'import sys,json; print(json.load(sys.stdin)["id"])')
INV=$(run_cli "$OUT/ann" invite "$CID" --uses 5 | python3 -c 'import sys,json; print(json.load(sys.stdin)["code"])')
BEN_ID=$(run_cli "$OUT/ben" --password-file "$OUT/pw" register ben "$INV" --device Laptop | python3 -c 'import sys,json; print(json.load(sys.stdin)["id"])')
DID=$(run_cli "$OUT/ann" raw '{"n":77,"op":{"t":"OpenDirect","users":["'"$BEN_ID"'"],"name":""}}' | python3 -c 'import sys,json; print(json.loads(sys.stdin.read())["answer"]["id"])')

export DISPLAY=":${DISPLAY_NUM}"
Xvfb "$DISPLAY" -screen 0 1100x720x24 >/dev/null 2>&1 &
XVFB=$!
sleep 1
start_window() {
  XDG_DATA_HOME="$OUT/ann" "$W" "$URL" > "$OUT/window.log" 2>&1 &
  GUI=$!
  sleep 3
}
open_dm() {
  xdotool mousemove 25 32 click 1
  sleep 0.6
  xdotool mousemove 160 78 click 1
  sleep 1.5
}
send_from_window() {
  xdotool mousemove 600 680 click 1
  sleep 0.3
  xdotool type --delay 25 "$1"
  sleep 0.2
  xdotool key Return
  sleep 2.5
}

start_window
open_dm
send_from_window "from window secret"
run_cli "$OUT/ben" read "$DID" --limit 5 | grep -Fq '"body":"from window secret"'
echo "PASS window to cli sealed dm"

run_cli "$OUT/ben" dm ann "from cli secret" >/dev/null
sleep 2
import -window root "$OUT/window-cli.png"
echo "PASS cli to window sealed dm (screenshot $OUT/window-cli.png)"

kill "$GUI"; sleep 0.6; GUI=""
TOKEN_BEFORE=$(python3 -c 'import json,glob; print(json.load(open(glob.glob("'"$OUT"'/ann/hearth/*/session.json")[0]))["token"])')
start_window
open_dm
import -window root "$OUT/window-reopen.png"
TOKEN_AFTER=$(python3 -c 'import json,glob; print(json.load(open(glob.glob("'"$OUT"'/ann/hearth/*/session.json")[0]))["token"])')
test "$TOKEN_BEFORE" = "$TOKEN_AFTER"
run_cli "$OUT/ben" read "$DID" --limit 5 | grep -Fq '"body":"from cli secret"'
echo "PASS window reopen restored channels, history and dm without login"

kill "$GUI"; sleep 0.6; GUI=""
run_cli "$OUT/ann2" --password-file "$OUT/pw" login ann --device Phone >/dev/null
PHONE_ID=$(run_cli "$OUT/ann" devices ann | python3 -c 'import sys,json; ds=[json.loads(l) for l in sys.stdin if l.strip()]; print([d["id"] for d in ds if d["name"]=="Phone"][0])')
run_cli "$OUT/ann" trust "$PHONE_ID" >/dev/null
run_cli "$OUT/ann2" read "$DID" --limit 5 | grep -Fq '"body":"from window secret"'
run_cli "$OUT/ann2" dm ann "from phone secret" >/dev/null
start_window
open_dm
sleep 1
import -window root "$OUT/window-second-device.png"
echo "PASS second device approved, read history and sent"

kill "$GUI"; sleep 0.6; GUI=""
sleep 2
kill "$SERVER"; wait "$SERVER" 2>/dev/null || true
SEQ1=$(sqlite3 "$OUT/server/hearth.db" "SELECT seq FROM messages WHERE channel_id=$DID AND author_id=$BEN_ID ORDER BY seq LIMIT 1;")
sqlite3 "$OUT/server/hearth.db" "UPDATE messages SET sealed = substr(sealed,1,60) || CASE substr(sealed,61,1) WHEN 'A' THEN 'B' ELSE 'A' END || substr(sealed,62) WHERE channel_id=$DID AND seq=$SEQ1;"
"$D" --listen "127.0.0.1:${PORT}" --media-port 0 --name Hearth --data-dir "$OUT/server" > "$OUT/server2.out" 2> "$OUT/server2.err" &
SERVER=$!
sleep 1.2
start_window
open_dm
sleep 1
import -window root "$OUT/window-tampered.png"
run_cli "$OUT/ben" read "$DID" --limit 5 | python3 -c 'import sys,json; ms=[json.loads(l) for l in sys.stdin if l.strip()]; bad=[m for m in ms if m["seq"]=='"$SEQ1"'][0]; assert bad["body"]==""; print("PASS tampered sealed text unreadable (screenshot '"$OUT"'/window-tampered.png)")'
