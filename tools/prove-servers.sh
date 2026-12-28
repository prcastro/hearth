#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${HEARTH_BIN:-/tmp/opencode/u4-servers/bin}
OUT=${HEARTH_SERVERS_DIR:-/tmp/opencode/hearth-servers-proof}
DISPLAY_NUM=${HEARTH_SERVERS_DISPLAY:-453}
HUB_PORT=${HEARTH_SERVERS_HUB_PORT:-18140}
N1_PORT=${HEARTH_SERVERS_N1_PORT:-18141}
N2_PORT=${HEARTH_SERVERS_N2_PORT:-18142}
unset HEARTH_BIN HEARTH_SERVERS_DIR HEARTH_SERVERS_DISPLAY HEARTH_SERVERS_HUB_PORT HEARTH_SERVERS_N1_PORT HEARTH_SERVERS_N2_PORT || true
rm -rf "$OUT"
mkdir -p "$OUT"/{hub,node1,node2,ann,nadmin1,nadmin2,shots}
if [ ! -x "$BIN/hearthd" ] || [ ! -x "$BIN/hearth-cli" ] || [ ! -x "$BIN/hearth" ] || [ "${HEARTH_SERVERS_REBUILD:-0}" = 1 ]; then
  mkdir -p "$BIN"
  export PATH="$HOME/.blood/toolchains/v0.0.25:$PATH"
  export BLOOD_CC="$ROOT/tools/cc"
  "$ROOT/tools/audio-libs.sh" linux
  (cd "$ROOT" && timeout 300 blood build apps/hearthd --release -o "$BIN/hearthd" >/dev/null)
  (cd "$ROOT" && timeout 300 blood build apps/hearth --release -o "$BIN/hearth" >/dev/null)
  (cd "$ROOT" && timeout 300 blood build apps/hearth-cli --release -o "$BIN/hearth-cli" >/dev/null)
fi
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
export DISPLAY=":${DISPLAY_NUM}"
Xvfb "$DISPLAY" -screen 0 1100x720x24 > "$OUT/xvfb.log" 2>&1 & XVFB=$!
sleep 1
XDG_DATA_HOME="$OUT/ann" XDG_CONFIG_HOME="$OUT/cfg" "$W" "$HUB_URL" > "$OUT/app.log" 2>&1 & APP=$!
sleep 3
WINDOW=$(xdotool search --name '^Hearth$' | head -1)
shot() { import -window "$WINDOW" "$OUT/shots/$1.png"; }
wide() { xdotool windowsize "$WINDOW" 1100 720; sleep 0.8; }
narrow() { xdotool windowsize "$WINDOW" 800 720; sleep 0.8; }
click() { xdotool mousemove "$1" "$2" click 1; sleep "${3:-0.8}"; }
south() { click 30 258 1.0; click 30 258 0.8; }
shot 01-hub
wide; shot 01-hub-wide
narrow; shot 01-hub-narrow
wide
click 189 660
click 400 654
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
click 189 660
click 400 654
sleep 0.5
click 400 293 1.2
click 707 430 3
grep -q "127.0.0.1:${N2_PORT}" "$OUT/ann/hearth/servers.json"
grep -q "127.0.0.1:${N1_PORT}" "$OUT/ann/hearth/servers.json"
click 110 103 1
wide; shot 05-multi-wide
narrow; shot 05-multi-narrow
wide
south
click 110 103 1
shot 06-south
kill "$HUB"
sleep 2
shot 07-hub-down-south
click 30 28 1.2
shot 08-hub-reconnecting
south
click 110 103 1
shot 09-south-while-hub-down
kill "$APP"
sleep 0.8
XDG_DATA_HOME="$OUT/ann" XDG_CONFIG_HOME="$OUT/cfg" "$W" "$HUB_URL" > "$OUT/app2.log" 2>&1 & APP=$!
sleep 3
WINDOW=$(xdotool search --name '^Hearth$' | head -1)
south
click 110 103 1
shot 09b-saved-node-with-hub-down
click 30 28 1.0
click 189 660
click 400 654 1
shot 09c-fleet-hub-down
xdotool key Escape
sleep 0.5
south
click 110 103 1
"$D" --config "$OUT/hub.conf" >> "$OUT/hub.log" 2>&1 & HUB=$!
sleep 4
click 30 28 1.2
shot 10-hub-restored
kill "$NODE2"
sleep 2
south
click 110 103 1
shot 11-node-down
"$D" --config "$OUT/node2.conf" >> "$OUT/node2.log" 2>&1 & NODE2=$!
sleep 4
shot 12-node-restored
click 189 660
click 400 686 0.8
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
echo "PASS servers proof screenshots in $OUT/shots"
