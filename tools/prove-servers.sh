#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/tools/proof-lib.sh"
OUT=$(mktemp -d "${TMPDIR:-/tmp}/hearth-servers-proof.XXXXXX")
BIN="$OUT/bin"
mkdir "$OUT"/{hub,node1,node2,ann,nadmin1,nadmin2,shots}
echo "proof files: $OUT"
build_programs "$BIN" \
  hearthd hearthd.main --release \
  hearth hearth.main --release \
  hearth-cli hearth_cli.main --release
read -r HUB_PORT N1_PORT N2_PORT < <(free_ports 3)
D="$BIN/hearthd"; C="$BIN/hearth-cli"; W="$BIN/hearth"
printf 'password-ann-1' > "$OUT/pw"
printf 'password-admin-1' > "$OUT/apw"
cat > "$OUT/hub.conf" <<EOC
mode = hub
name = Fleet Hub
listen = 127.0.0.1:${HUB_PORT}
media_port = 0
data_dir = $OUT/hub
allow_plain = true
EOC
"$D" --config "$OUT/hub.conf" > "$OUT/hub.log" 2>&1 & HUB=$!
XVFB=""; APP=""; NODE1=""; NODE2=""
cleanup() {
  [ -n "${APP:-}" ] && kill "$APP" 2>/dev/null || true
  [ -n "${XVFB:-}" ] && kill "$XVFB" 2>/dev/null || true
  [ -n "${NODE1:-}" ] && kill "$NODE1" 2>/dev/null || true
  [ -n "${NODE2:-}" ] && kill "$NODE2" 2>/dev/null || true
  [ -n "${HUB:-}" ] && kill "$HUB" 2>/dev/null || true
  wait 2>/dev/null || true
}
trap cleanup EXIT
sleep 1.2
require_running "$HUB" "the hub" "$OUT"
HUB_URL="ws://127.0.0.1:${HUB_PORT}/gateway"
HUB_INV=$(sed -n 's/^admin invite: //p' "$OUT/hub.log")
run_hub() { XDG_DATA_HOME="$OUT/ann" "$C" "$HUB_URL" "$@"; }
ANN_ID=$(run_hub --password-file "$OUT/pw" register ann "$HUB_INV" --device Desktop | python3 -c 'import sys,json; print(json.load(sys.stdin)["id"])')
HUB_COMM=$(run_hub create-community "Hub Space" | python3 -c 'import sys,json; print(json.load(sys.stdin)["id"])')
run_hub create-channel "$HUB_COMM" general --kind text >/dev/null
ADD1=$(run_hub raw '{"n":10,"op":{"t":"AddServer","name":"North"}}')
ADD2=$(run_hub raw '{"n":11,"op":{"t":"AddServer","name":"South"}}')
read -r N1_ID N1_TOKEN < <(printf '%s' "$ADD1" | python3 -c 'import sys,json; a=json.load(sys.stdin)["answer"]; print(a["server"]["id"], a["token"])')
read -r N2_ID N2_TOKEN < <(printf '%s' "$ADD2" | python3 -c 'import sys,json; a=json.load(sys.stdin)["answer"]; print(a["server"]["id"], a["token"])')
cat > "$OUT/node1.conf" <<EOC
mode = node
name = North
listen = 127.0.0.1:${N1_PORT}
media_port = 0
data_dir = $OUT/node1
allow_plain = true
hub_address = $HUB_URL
hub_token = $N1_TOKEN
public_address = ws://127.0.0.1:${N1_PORT}/gateway
fleet_open = true
EOC
cat > "$OUT/node2.conf" <<EOC
mode = node
name = South
listen = 127.0.0.1:${N2_PORT}
media_port = 0
data_dir = $OUT/node2
allow_plain = true
hub_address = $HUB_URL
hub_token = $N2_TOKEN
public_address = ws://127.0.0.1:${N2_PORT}/gateway
fleet_open = true
EOC
"$D" --config "$OUT/node1.conf" > "$OUT/node1.log" 2>&1 & NODE1=$!
"$D" --config "$OUT/node2.conf" > "$OUT/node2.log" 2>&1 & NODE2=$!
sleep 1.5
require_running "$NODE1" "the north server" "$OUT"
require_running "$NODE2" "the south server" "$OUT"
N1_URL="ws://127.0.0.1:${N1_PORT}/gateway"
N2_URL="ws://127.0.0.1:${N2_PORT}/gateway"
N1_INV=$(sed -n 's/^admin invite: //p' "$OUT/node1.log")
N2_INV=$(sed -n 's/^admin invite: //p' "$OUT/node2.log")
XDG_DATA_HOME="$OUT/nadmin1" "$C" "$N1_URL" --password-file "$OUT/apw" register northadmin "$N1_INV" --device Desktop >/dev/null
XDG_DATA_HOME="$OUT/nadmin2" "$C" "$N2_URL" --password-file "$OUT/apw" register southadmin "$N2_INV" --device Desktop >/dev/null
N1_COMM=$(XDG_DATA_HOME="$OUT/nadmin1" "$C" "$N1_URL" create-community "North Space" | python3 -c 'import sys,json; print(json.load(sys.stdin)["id"])')
N2_COMM=$(XDG_DATA_HOME="$OUT/nadmin2" "$C" "$N2_URL" create-community "South Space" | python3 -c 'import sys,json; print(json.load(sys.stdin)["id"])')
sleep 1
run_hub raw '{"n":12,"op":{"t":"ListServers"}}' | grep -q '"online":true'
start_display "$OUT/display"
XVFB=$DISPLAY_PID
export DISPLAY="$DISPLAY_NAME"
XDG_DATA_HOME="$OUT/ann" XDG_CONFIG_HOME="$OUT/cfg" "$W" "$HUB_URL" > "$OUT/app.log" 2>&1 & APP=$!
sleep 3
WINDOW=$(xdotool search --name '^Hearth$' | head -1)
shot() { import -window "$WINDOW" "$OUT/shots/$1.png"; }
wide() { xdotool windowsize "$WINDOW" 1100 720; sleep 0.8; }
narrow() { xdotool windowsize "$WINDOW" 800 720; sleep 0.8; }
click() { xdotool mousemove "$1" "$2" click 1; sleep "${3:-0.8}"; }
account_menu() { click 265 692; }
south() { click 30 "$1" 1.0; click 30 "$2" 0.8; }
shot 01-hub
wide; shot 01-hub-wide
narrow; shot 01-hub-narrow
wide
account_menu
click 400 658
sleep 0.5
shot 02-fleet
click 400 245 1.2
shot 03-enter-offer
click 707 430 3
grep -q "127.0.0.1:${N1_PORT}" "$OUT/ann/hearth/servers.json"
click 110 103 1
shot 04-node-north
wide; shot 04-node-north-wide
narrow; shot 04-node-north-narrow
wide
click 30 30 1.2
account_menu
click 400 658
sleep 0.5
click 400 293 1.2
click 707 430 3
grep -q "127.0.0.1:${N2_PORT}" "$OUT/ann/hearth/servers.json"
grep -q "127.0.0.1:${N1_PORT}" "$OUT/ann/hearth/servers.json"
click 110 103 1
wide; shot 05-multi-wide
narrow; shot 05-multi-narrow
wide
south 258 258
click 110 103 1
shot 06-south
kill "$HUB"
sleep 2
shot 07-hub-down-south
click 30 28 1.2
shot 08-hub-reconnecting
south 285 258
click 110 103 1
shot 09-south-while-hub-down
kill "$APP"
sleep 0.8
XDG_DATA_HOME="$OUT/ann" XDG_CONFIG_HOME="$OUT/cfg" "$W" "$HUB_URL" > "$OUT/app2.log" 2>&1 & APP=$!
sleep 3
WINDOW=$(xdotool search --name '^Hearth$' | head -1)
south 285 258
click 110 103 1
shot 09b-saved-node-with-hub-down
click 30 28 1.0
account_menu
click 400 658 1
shot 09c-fleet-hub-down
xdotool key Escape
sleep 0.5
south 285 258
click 110 103 1
"$D" --config "$OUT/hub.conf" >> "$OUT/hub.log" 2>&1 & HUB=$!
sleep 12
click 30 28 1.2
shot 10-hub-restored
kill "$NODE2"
sleep 2
south 258 285
click 110 130 1
shot 11-node-down
"$D" --config "$OUT/node2.conf" >> "$OUT/node2.log" 2>&1 & NODE2=$!
sleep 12
shot 12-node-restored
account_menu
click 400 690 0.8
shot 13-remove-confirm
click 690 409 2
sleep 1
python3 - <<PY
import json
m=json.load(open("$OUT/ann/hearth/servers.json"))
assert len(m["servers"])==2, m
assert not any("${N2_PORT}" in s["address"] for s in m["servers"]), m
PY
shot 14-after-remove
sha256sum "$D" "$C" "$W"
rm -rf "$BIN"
echo "PASS servers proof screenshots in $OUT/shots"
