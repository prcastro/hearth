#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/tools/proof-lib.sh"
OUT=$(mktemp -d "${TMPDIR:-/tmp}/hearth-voice-proof.XXXXXX")
BIN="$OUT/bin"
mkdir "$OUT"/{server,ann,ben,live}
echo "proof files: $OUT"
build_programs "$BIN" \
  hearthd hearthd.main --release \
  hearth hearth.main --release \
  hearth-cli hearth_cli.main --release
read -r PORT MEDIA PROXY_PORT < <(free_ports 3)
URL="ws://127.0.0.1:${PORT}/gateway"

XVFB1=""; XVFB2=""; GA=""; GB=""; SPID=""; PROXY_PID=""
cleanup() {
  set +e
  [ -n "${GA:-}" ] && kill "$GA" 2>/dev/null
  [ -n "${GB:-}" ] && kill "$GB" 2>/dev/null
  [ -n "${PROXY_PID:-}" ] && kill "$PROXY_PID" 2>/dev/null
  [ -n "${XVFB1:-}" ] && kill "$XVFB1" 2>/dev/null
  [ -n "${XVFB2:-}" ] && kill "$XVFB2" 2>/dev/null
  [ -n "${SPID:-}" ] && kill "$SPID" 2>/dev/null
  wait 2>/dev/null
}
trap cleanup EXIT

VOICE_PROOF_MEDIA_PORT="$PROXY_PORT" "$BIN/hearthd" --listen "127.0.0.1:${PORT}" --media-port "$MEDIA" --public-host 127.0.0.2 --name Hearth --data-dir "$OUT/server" >"$OUT/server.out" 2>"$OUT/server.err" &
SPID=$!
for ((attempt=0; attempt<100; attempt++)); do
  if [ -f "$OUT/server.out" ] && grep -q '^admin invite: .' "$OUT/server.out"; then break; fi
  kill -0 "$SPID" 2>/dev/null || break
  sleep 0.1
done
require_running "$SPID" "the server" "$OUT"
INV=$(sed -n 's/^admin invite: //p' "$OUT/server.out")
if [ -z "$INV" ]; then
  echo "hearthd printed no admin invite" >&2
  exit 1
fi
printf 'password123\n' > "$OUT/pw"
XDG_DATA_HOME="$OUT/ann" "$BIN/hearth-cli" "$URL" --password-file "$OUT/pw" register ann "$INV" --device Desktop > "$OUT/ann-reg.out"
COMM=$(XDG_DATA_HOME="$OUT/ann" "$BIN/hearth-cli" "$URL" create-community Club | json_field id)
XDG_DATA_HOME="$OUT/ann" "$BIN/hearth-cli" "$URL" create-channel "$COMM" Lounge --kind voice > "$OUT/channel.out"
BINV=$(XDG_DATA_HOME="$OUT/ann" "$BIN/hearth-cli" "$URL" invite "$COMM" | json_field code)
XDG_DATA_HOME="$OUT/ben" "$BIN/hearth-cli" "$URL" --password-file "$OUT/pw" register ben "$BINV" --device Desktop > "$OUT/ben-reg.out"

make_tone "$OUT/ann_in.raw" 440 11
make_tone "$OUT/ben_in.raw" 880 11

start_display "$OUT/display-ann"
XVFB1=$DISPLAY_PID; DISPLAY_A=$DISPLAY_NAME
start_display "$OUT/display-ben"
XVFB2=$DISPLAY_PID; DISPLAY_B=$DISPLAY_NAME
keep_test_tones "$OUT/ann/config"
keep_test_tones "$OUT/ben/config"
DISPLAY="$DISPLAY_A" XDG_DATA_HOME="$OUT/ann" XDG_CONFIG_HOME="$OUT/ann/config" HEARTH_VOICE_BACKEND=File HEARTH_VOICE_CAPTURE="$OUT/ann_in.raw" HEARTH_VOICE_PLAYBACK="$OUT/ann_out.raw" HEARTH_VOICE_STATS=1 "$BIN/hearth" "$URL" >"$OUT/window-ann.log" 2>&1 & GA=$!
DISPLAY="$DISPLAY_B" XDG_DATA_HOME="$OUT/ben" XDG_CONFIG_HOME="$OUT/ben/config" HEARTH_VOICE_BACKEND=File HEARTH_VOICE_CAPTURE="$OUT/ben_in.raw" HEARTH_VOICE_PLAYBACK="$OUT/ben_out.raw" HEARTH_VOICE_STATS=1 "$BIN/hearth" "$URL" >"$OUT/window-ben.log" 2>&1 & GB=$!
sleep 3
"$BIN/proof" lossy "127.0.0.2:$PROXY_PORT" "127.0.0.1:$MEDIA" >"$OUT/proxy.json" 2>"$OUT/proxy.log" &
PROXY_PID=$!
sleep 0.2
require_running "$PROXY_PID" "the voice proxy" "$OUT"
WA=$(DISPLAY="$DISPLAY_A" xdotool search --name Hearth | head -1)
WB=$(DISPLAY="$DISPLAY_B" xdotool search --name Hearth | head -1)
join_call() {
  export DISPLAY=$1
  xdotool windowfocus "$2"
  sleep 0.2
  click_at VOICE_CHANNEL
  sleep 0.8
  click_at MEMBERS_TOGGLE
  sleep 0.8
  click_at JOIN_VOICE
}
join_call "$DISPLAY_A" "$WA"
join_call "$DISPLAY_B" "$WB"
sleep 1.6
DISPLAY="$DISPLAY_A" import -window "$WA" "$OUT/live/01-ann-before-move.png"
DISPLAY="$DISPLAY_B" import -window "$WB" "$OUT/live/01-ben-before-move.png"
sleep 2.8
DISPLAY="$DISPLAY_A" import -window "$WA" "$OUT/live/02-ann-after-move1.png"
DISPLAY="$DISPLAY_B" import -window "$WB" "$OUT/live/02-ben-after-move1.png"
sleep 3.0
DISPLAY="$DISPLAY_A" import -window "$WA" "$OUT/live/03-ann-after-move2.png"
DISPLAY="$DISPLAY_B" import -window "$WB" "$OUT/live/03-ben-after-move2.png"
sleep 1.0
kill "$GA" "$GB" 2>/dev/null || true
wait "$GA" 2>/dev/null || true; wait "$GB" 2>/dev/null || true
GA=""; GB=""
kill "$PROXY_PID" 2>/dev/null || true
if ! wait "$PROXY_PID"; then
  echo "FAIL the voice proxy stopped early: $(tail -1 "$OUT/proxy.log")" >&2
  exit 1
fi
PROXY_PID=""
cat "$OUT/proxy.log" "$OUT/proxy.json"
"$BIN/proof" heard Ann "$OUT/ann_out.raw" 880
"$BIN/proof" heard Ben "$OUT/ben_out.raw" 440
check_json "the proxy did not carry, lose, reorder and move enough voice packets" '
  length == 1 and (.[0]
    | .to_server.audio > 200 and .to_clients.audio > 400 and .moved_twice >= 2
      and .to_server.dropped > 0 and .to_clients.dropped > 0
      and .to_server.reordered > 0 and .to_clients.reordered > 0
      and .to_clients.challenges >= 4 and .to_server.challenge_answers >= 2)' "$OUT/proxy.json"
echo "PASS voice proxy proof"
rm -rf "$BIN"
