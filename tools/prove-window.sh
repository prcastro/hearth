#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/tools/proof-lib.sh"
OUT=$(mktemp -d "${TMPDIR:-/tmp}/hearth-window-proof.XXXXXX")
BIN="$OUT/bin"
mkdir "$OUT/server"
echo "proof files: $OUT"
build_programs "$BIN" \
  hearthd hearthd.main --dev \
  hearth-cli hearth_cli.main --dev \
  hearth-window hearth.main --dev \
  hearth-demo hearth_demo.main --dev
read -r PORT PROXY_PORT < <(free_ports 2)
D="$BIN/hearthd"; C="$BIN/hearth-cli"; W="$BIN/hearth-window"
URL="ws://127.0.0.1:${PROXY_PORT}/gateway"
WINDOW_URL="$URL"
"$BIN/proof" frames "$OUT/frames.log" "127.0.0.1:$PROXY_PORT" "127.0.0.1:$PORT" &
PROXY=$!
printf 'password123\n' > "$OUT/pw"
"$D" --listen "127.0.0.1:${PORT}" --media-port 0 --name Hearth --data-dir "$OUT/server" > "$OUT/server.out" 2> "$OUT/server.err" &
SERVER=$!
XVFB=""; GUI=""; EMOJI_XVFB=""; EMOJI_GUI=""
cleanup() {
  [ -n "${EMOJI_GUI:-}" ] && kill "$EMOJI_GUI" 2>/dev/null || true
  [ -n "${EMOJI_XVFB:-}" ] && kill "$EMOJI_XVFB" 2>/dev/null || true
  [ -n "${GUI:-}" ] && kill "$GUI" 2>/dev/null || true
  [ -n "${XVFB:-}" ] && kill "$XVFB" 2>/dev/null || true
  kill "$SERVER" 2>/dev/null || true
  kill "${PROXY:-0}" 2>/dev/null || true
  wait 2>/dev/null || true
}
trap cleanup EXIT
sleep 1.2
require_running "$PROXY" "the frame proxy" "$OUT"
require_running "$SERVER" "the server" "$OUT"
INV0=$(sed -n 's/^admin invite: //p' "$OUT/server.out")
run_cli() { local dir="$1"; shift; XDG_DATA_HOME="$dir" "$C" "$URL" "$@"; }

run_cli "$OUT/ann" --password-file "$OUT/pw" register ann "$INV0" --device Desktop | json_field id >/dev/null
CID=$(run_cli "$OUT/ann" create-community Club | json_field id)
INV=$(run_cli "$OUT/ann" invite "$CID" --uses 5 | json_field code)
BEN_ID=$(run_cli "$OUT/ben" --password-file "$OUT/pw" register ben "$INV" --device Laptop | json_field id)
DID=$(run_cli "$OUT/ann" raw '{"n":77,"op":{"t":"OpenDirect","users":["'"$BEN_ID"'"],"name":""}}' | json_field answer.id)

start_display "$OUT/display"
XVFB=$DISPLAY_PID
export DISPLAY="$DISPLAY_NAME"
start_window() {
  XDG_DATA_HOME="$OUT/ann" "$W" "$WINDOW_URL" > "$OUT/window.log" 2>&1 &
  GUI=$!
  sleep 3
}
open_dm() {
  click_at HOME
  sleep 0.6
  click_at FIRST_CHAT
  sleep 0.5
  click_at MEMBERS_TOGGLE
  sleep 1.5
}
send_from_window() {
  click_at COMPOSER
  sleep 0.3
  xdotool type --delay 25 "$1"
  sleep 0.2
  xdotool key Return
  sleep 2.5
}

session_token() {
  cat "$OUT"/ann/hearth/*/session.json | json_field active.token
}

start_window
open_dm
send_from_window "from window secret"
run_cli "$OUT/ben" read "$DID" --limit 5 | grep -Fq '"body":"from window secret"'
echo "PASS window to cli sealed dm"

click_at COMPOSER
sleep 0.3
xdotool key Up
sleep 0.5
xdotool key ctrl+a
sleep 0.2
xdotool type --delay 25 "edited from window secret"
sleep 0.2
xdotool key Return
sleep 2.5
run_cli "$OUT/ben" read "$DID" --limit 5 | grep -Fq '"body":"edited from window secret"'
echo "PASS window edit sealed dm"

point_at LAST_MESSAGE
sleep 0.5
click_at ADD_REACTION
sleep 0.8
import -window root "$OUT/window-reaction-picker.png"
xdotool key Return
sleep 2.5
run_cli "$OUT/ben" read "$DID" --limit 5 | grep -Fq '"emoji":"👍"'
echo "PASS window reaction sealed dm (screenshot $OUT/window-reaction-picker.png)"

for marker in "from window secret" "edited from window secret" "👍"; do
  if grep -a -F -q "$marker" "$OUT/frames.log"; then
    echo "FAIL plain text in captured frames: $marker" >&2
    exit 1
  fi
done
DB_DUMP=$(sqlite3 "$OUT/server/hearth.db" "SELECT body FROM messages WHERE channel_id=$DID; SELECT emoji FROM reactions;")
for marker in "from window secret" "edited from window secret" "👍"; do
  if printf '%s' "$DB_DUMP" | grep -F -q "$marker"; then
    echo "FAIL plain text in server database: $marker" >&2
    exit 1
  fi
  for db in "$OUT/server"/hearth.db*; do
    [ -f "$db" ] || continue
    if grep -a -F -q "$marker" "$db"; then
      echo "FAIL plain text in database file $db: $marker" >&2
      exit 1
    fi
  done
done
echo "PASS sealed edit and reaction absent from frames and server database"

run_cli "$OUT/ben" dm ann "from cli secret" >/dev/null
sleep 2
import -window root "$OUT/window-cli.png"
echo "PASS cli to window sealed dm (screenshot $OUT/window-cli.png)"

kill "$GUI"; sleep 0.6; GUI=""
TOKEN_BEFORE=$(session_token)
start_window
open_dm
import -window root "$OUT/window-reopen.png"
TOKEN_AFTER=$(session_token)
test "$TOKEN_BEFORE" = "$TOKEN_AFTER"
run_cli "$OUT/ben" read "$DID" --limit 5 | grep -Fq '"body":"from cli secret"'
echo "PASS window reopen restored channels, history and dm without login"

kill "$GUI"; sleep 0.6; GUI=""
run_cli "$OUT/ann" whoami > "$OUT/ann-desktop.json"
ANN_DEVICE=$(json_field device < "$OUT/ann-desktop.json")
ANN_CODE=$(json_field code < "$OUT/ann-desktop.json")
start_window
open_dm
run_cli "$OUT/ann2" --password-file "$OUT/pw" login ann --device Phone > "$OUT/phone-login.json"
PHONE_ID=$(json_field device < "$OUT/phone-login.json")
sleep 1.5
import -window root "$OUT/window-before-device-click.png"
assert_phone_waiting() {
  test "$(sqlite3 "$OUT/server/hearth.db" "SELECT vouched_by FROM devices WHERE id=$PHONE_ID;")" = 0
  test "$(sqlite3 "$OUT/server/hearth.db" "SELECT count(*) FROM letters WHERE to_device_id=$PHONE_ID;")" = 0
}
assert_phone_waiting
click_at FIRST_CHAT
sleep 0.6
import -window root "$OUT/window-misplaced-device-click.png"
assert_phone_waiting
xdotool key Escape
click_at APPROVE_DEVICE
sleep 0.6
import -window root "$OUT/window-compare-devices.png"
assert_phone_waiting
xdotool key Tab Return
for attempt in {1..60}; do
  if [ "$(sqlite3 "$OUT/server/hearth.db" "SELECT count(*) FROM letters WHERE to_device_id=$PHONE_ID;")" -gt 0 ]; then break; fi
  sleep 0.2
done
test "$(sqlite3 "$OUT/server/hearth.db" "SELECT vouched_by FROM devices WHERE id=$PHONE_ID;")" = "$ANN_DEVICE"
test "$(sqlite3 "$OUT/server/hearth.db" "SELECT count(*) FROM letters WHERE to_device_id=$PHONE_ID;")" -gt 0
import -window root "$OUT/window-history-approved.png"
echo "PASS misplaced click leaves the device waiting; explicit window confirmation sends history"
kill "$GUI"; sleep 0.6; GUI=""
run_cli "$OUT/ann2" send "$DID" "before sending history back" > "$OUT/phone-before-return-send.json"
run_cli "$OUT/ann2" read "$DID" --limit 5 > "$OUT/phone-before-confirmation.jsonl"
if grep -Eq '"body":"(edited from window secret|from cli secret)"' "$OUT/phone-before-confirmation.jsonl"; then
  echo "FAIL phone opened history before confirming the desktop" >&2
  exit 1
fi
run_cli "$OUT/ann2" confirm-device "$ANN_DEVICE" "$ANN_CODE" > "$OUT/confirm-desktop.json" 2> "$OUT/confirm-desktop.err"
grep -Fq '"handed_over":false' "$OUT/confirm-desktop.json"
grep -Fq "trust $ANN_DEVICE $ANN_CODE" "$OUT/confirm-desktop.err"
run_cli "$OUT/ann" read "$DID" --limit 5 > "$OUT/desktop-before-history-back.jsonl"
if grep -Fq '"body":"before sending history back"' "$OUT/desktop-before-history-back.jsonl"; then
  echo "FAIL receiving history also sent history back" >&2
  exit 1
fi
run_cli "$OUT/ann2" trust "$ANN_DEVICE" "$ANN_CODE" > "$OUT/send-history-back.json"
grep -Fq '"handed_over":true' "$OUT/send-history-back.json"
run_cli "$OUT/ann" read "$DID" --limit 5 > "$OUT/desktop-after-history-back.jsonl"
grep -Fq '"body":"before sending history back"' "$OUT/desktop-after-history-back.jsonl"
echo "PASS the desktop can read the phone's earlier message after the separate history transfer back"
run_cli "$OUT/ann2" read "$DID" --limit 5 > "$OUT/phone-after-confirmation.jsonl"
grep -Fq '"body":"edited from window secret"' "$OUT/phone-after-confirmation.jsonl"
grep -Fq '"body":"from cli secret"' "$OUT/phone-after-confirmation.jsonl"
check_json "the phone does not confirm both old messages" '
  all(has("body")) and (
    map(select(.body == "edited from window secret" or .body == "from cli secret"))
    | length == 2 and all(.device_confirmed == true and .order_confirmed == true)
  )' "$OUT/phone-after-confirmation.jsonl"
ORIGINAL_ID=$(jq -er 'select(.body == "edited from window secret").id' "$OUT/phone-after-confirmation.jsonl")
run_cli "$OUT/ann2" send "$DID" "from phone secret" > "$OUT/phone-send.json"
run_cli "$OUT/ann2" reply "$DID" "$ORIGINAL_ID" "reply from phone secret" > "$OUT/phone-reply.json"
check_json "the phone's reply is not a sealed answer to the old message" \
  --arg channel "$DID" --arg thread "$ORIGINAL_ID" --arg device "$PHONE_ID" '
  length == 1 and (.[0]
    | .channel == $channel and .thread == $thread and .device == $device and (.sealed | length) > 0)' "$OUT/phone-reply.json"
run_cli "$OUT/ann2" edit "$DID" "$ORIGINAL_ID" "edited from phone secret" > "$OUT/phone-edit.json"
run_cli "$OUT/ben" read "$DID" --limit 15 > "$OUT/contact-after-phone-edit.jsonl"
check_json "the contact does not confirm what the phone sent and edited" \
  --arg id "$ORIGINAL_ID" --arg device "$PHONE_ID" '
  map(select(.id == $id)) as $edited
  | map(select(.body == "from phone secret")) as $sent
  | all(has("id") and has("body"))
    and ($edited | length) == 1 and $edited[0].body == "edited from phone secret" and ($sent | length) == 1
    and ($edited + $sent | all(.device == $device and .device_confirmed == true and .order_confirmed == true))
  ' "$OUT/contact-after-phone-edit.jsonl"
start_window
open_dm
sleep 1
import -window root "$OUT/window-second-device.png"
echo "PASS both code checks, readable history, a reply to an old message, and the phone’s send and edit after the contact reopened"

kill "$GUI"; sleep 0.6; GUI=""

run_cli "$OUT/ben2" --password-file "$OUT/pw" login ben --device Tablet > "$OUT/tablet-login.json"
TABLET_ID=$(json_field device < "$OUT/tablet-login.json")
TABLET_CODE=$(json_field code < "$OUT/tablet-login.json")
run_cli "$OUT/ben" whoami > "$OUT/ben-desktop.json"
BEN_DEVICE=$(json_field device < "$OUT/ben-desktop.json")
BEN_CODE=$(json_field code < "$OUT/ben-desktop.json")
run_cli "$OUT/ann" send "$DID" "before tablet vouch" >/dev/null 2> "$OUT/ann-waiting.err"
sleep 1
if run_cli "$OUT/ben2" read "$DID" --limit 10 | grep -Fq '"body":"before tablet vouch"'; then
  echo "FAIL an unvouched device read a message before vouch" >&2
  exit 1
fi
echo "PASS unvouched device receives nothing before vouch"
run_cli "$OUT/ben" trust "$TABLET_ID" "$TABLET_CODE" > "$OUT/trust-tablet.json"
grep -Fq '"handed_over":true' "$OUT/trust-tablet.json"
run_cli "$OUT/ben2" read "$DID" --limit 10 > "$OUT/tablet-before-confirmation.jsonl"
if grep -Fq '"body":"from cli secret"' "$OUT/tablet-before-confirmation.jsonl"; then
  echo "FAIL tablet opened history before confirming the desktop" >&2
  exit 1
fi
run_cli "$OUT/ben2" confirm-device "$BEN_DEVICE" "$BEN_CODE" > "$OUT/confirm-ben-desktop.json"
grep -Fq '"handed_over":false' "$OUT/confirm-ben-desktop.json"
run_cli "$OUT/ben2" read "$DID" --limit 10 > "$OUT/tablet-after-confirmation.jsonl"
grep -Fq '"body":"from cli secret"' "$OUT/tablet-after-confirmation.jsonl"
sleep 1
run_cli "$OUT/ann" send "$DID" "after tablet vouch" >/dev/null 2> "$OUT/ann-after.err"
sleep 1
if grep -Eq '"notice":"(waiting_device|changed_keys)"' "$OUT/ann-after.err"; then
  echo "FAIL contact saw a warning after a proper vouch" >&2
  cat "$OUT/ann-after.err" >&2
  exit 1
fi
run_cli "$OUT/ann" read "$DID" --limit 10 > "$OUT/ann-after-tablet.jsonl"
run_cli "$OUT/ben2" read "$DID" --limit 10 > "$OUT/tablet-final.jsonl"
for history in ann-after-tablet tablet-final; do
  check_json "$history does not confirm the message after the vouch" '
    all(has("body")) and (
      map(select(.body == "after tablet vouch"))
      | length == 1 and all(.device_confirmed == true and .order_confirmed == true)
    )' "$OUT/$history.jsonl"
done
echo "PASS a contact sees an honest vouch with no warning and the new device catches up"
sleep 2
kill "$SERVER"; wait "$SERVER" 2>/dev/null || true
SEQ1=$(sqlite3 "$OUT/server/hearth.db" "SELECT seq FROM messages WHERE channel_id=$DID AND author_id=$BEN_ID ORDER BY seq LIMIT 1;")
sqlite3 "$OUT/server/hearth.db" "UPDATE messages SET sealed = substr(sealed,1,60) || CASE substr(sealed,61,1) WHEN 'A' THEN 'B' ELSE 'A' END || substr(sealed,62) WHERE channel_id=$DID AND seq=$SEQ1;"
"$D" --listen "127.0.0.1:${PORT}" --media-port 0 --name Hearth --data-dir "$OUT/server" > "$OUT/server2.out" 2> "$OUT/server2.err" &
SERVER=$!
sleep 1.2
require_running "$SERVER" "the restarted server" "$OUT"
start_window
open_dm
sleep 1
import -window root "$OUT/window-tampered.png"
run_cli "$OUT/ben" read "$DID" --limit 30 | check_json "the tampered message is still readable" --argjson seq "$SEQ1" '
  all(has("seq")) and (map(select(.seq == $seq)) | length > 0 and .[0].body == "")'
echo "PASS tampered sealed text unreadable (screenshot $OUT/window-tampered.png)"

start_display "$OUT/emoji-display"
EMOJI_XVFB=$DISPLAY_PID
EMOJI_DISPLAY="$DISPLAY_NAME"
DISPLAY="$EMOJI_DISPLAY" HEARTH_DEMO=emoji XDG_DATA_HOME="$OUT/emoji" "$BIN/hearth-demo" > "$OUT/emoji.log" 2>&1 &
EMOJI_GUI=$!
sleep 3
DISPLAY="$EMOJI_DISPLAY" import -window root "$OUT/window-emoji.png"
test -s "$OUT/window-emoji.png"
if grep -q "emoji font unavailable" "$OUT/emoji.log"; then
  echo "FAIL emoji font did not load in the window" >&2
  cat "$OUT/emoji.log" >&2
  exit 1
fi
echo "PASS emoji message, reactions, name and channel drawn in a real window (screenshot $OUT/window-emoji.png)"
rm -rf "$BIN"
