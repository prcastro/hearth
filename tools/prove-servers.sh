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
run_hub --password-file "$OUT/pw" register ann "$HUB_INV" --device Desktop | json_field id >/dev/null
run_hub create-community "Hub Space" >/dev/null
added_token() {
  json_field 'answer | select(.server.id).token'
}
N1_TOKEN=$(run_hub raw '{"n":10,"op":{"t":"AddServer","name":"North"}}' | added_token)
N2_TOKEN=$(run_hub raw '{"n":11,"op":{"t":"AddServer","name":"South"}}' | added_token)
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
XDG_DATA_HOME="$OUT/nadmin1" "$C" "$N1_URL" create-community "North Space" | json_field id >/dev/null
XDG_DATA_HOME="$OUT/nadmin2" "$C" "$N2_URL" create-community "South Space" | json_field id >/dev/null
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
click() {
  click_at "$1"
  sleep "${2:-0.8}"
}
south() {
  click "$1" 1.0
  click "$2" 0.8
}
shot 01-hub
wide; shot 01-hub-wide
narrow; shot 01-hub-narrow
wide
click SETTINGS
click SETTINGS_SERVERS
sleep 0.5
shot 02-fleet
click NORTH_IN_LIST 1.2
shot 03-enter-offer
click ENTER_SERVER 3
grep -q "127.0.0.1:${N1_PORT}" "$OUT/ann/hearth/servers.json"
click FIRST_CHANNEL 1
shot 04-node-north
wide; shot 04-node-north-wide
narrow; shot 04-node-north-narrow
wide
click HOME 1.2
click SETTINGS
click SETTINGS_SERVERS
sleep 0.5
click SOUTH_IN_LIST 1.2
click ENTER_SERVER 3
grep -q "127.0.0.1:${N2_PORT}" "$OUT/ann/hearth/servers.json"
grep -q "127.0.0.1:${N1_PORT}" "$OUT/ann/hearth/servers.json"
click FIRST_CHANNEL 1
wide; shot 05-multi-wide
narrow; shot 05-multi-narrow
wide
south SOUTH SOUTH
click FIRST_CHANNEL 1
shot 06-south
kill "$HUB"
sleep 2
shot 07-hub-down-south
click HOME 1.2
shot 08-hub-reconnecting
south SOUTH_WHILE_RECONNECTING SOUTH
click FIRST_CHANNEL 1
shot 09-south-while-hub-down
kill "$APP"
sleep 0.8
XDG_DATA_HOME="$OUT/ann" XDG_CONFIG_HOME="$OUT/cfg" "$W" "$HUB_URL" > "$OUT/app2.log" 2>&1 & APP=$!
sleep 3
WINDOW=$(xdotool search --name '^Hearth$' | head -1)
south SOUTH_WHILE_RECONNECTING SOUTH
click FIRST_CHANNEL 1
shot 09b-saved-node-with-hub-down
click HOME 1.0
click SETTINGS
click SETTINGS_SERVERS 1
shot 09c-fleet-hub-down
xdotool key Escape
sleep 0.5
south SOUTH_WHILE_RECONNECTING SOUTH
click FIRST_CHANNEL 1
"$D" --config "$OUT/hub.conf" >> "$OUT/hub.log" 2>&1 & HUB=$!
sleep 12
click HOME 1.2
shot 10-hub-restored
kill "$NODE2"
sleep 2
south SOUTH SOUTH_WHILE_RECONNECTING
click FIRST_CHANNEL_WHILE_RECONNECTING 1
shot 11-node-down
"$D" --config "$OUT/node2.conf" >> "$OUT/node2.log" 2>&1 & NODE2=$!
sleep 12
shot 12-node-restored
click SETTINGS
click SETTINGS_REMOVE_SERVER 0.8
shot 13-remove-confirm
click REMOVE_SERVER 2
sleep 1
check_json "the saved list still has the removed server" --arg port "$N2_PORT" '
  length == 1 and (.[0].servers | length == 2 and all(.address | contains($port) | not))' "$OUT/ann/hearth/servers.json"
shot 14-after-remove
sha256sum "$D" "$C" "$W"
rm -rf "$BIN"
echo "PASS servers proof screenshots in $OUT/shots"
