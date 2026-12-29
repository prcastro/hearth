#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/tools/proof-lib.sh"
OUT=$(mktemp -d "${TMPDIR:-/tmp}/hearth-screens.XXXXXX")
echo "proof files: $OUT"
BIN="$OUT/bin"
build_programs "$BIN" \
    hearthd hearthd.main --release \
    hearth hearth.main --release \
    hearth-cli hearth_cli.main --release
read -r PORT MEDIA < <(free_ports 2)
URL="ws://127.0.0.1:$PORT/gateway"
pids=()
displays=()
cleanup() {
    kill "${pids[@]}" 2>/dev/null || true
    wait || true
}
trap cleanup EXIT
mkdir "$OUT"/{server,ann,ben,cam}
"$BIN/hearthd" --listen "127.0.0.1:$PORT" --media-port "$MEDIA" --public-host 127.0.0.1 \
    --name Hearth --data-dir "$OUT/server" >"$OUT/server.out" 2>"$OUT/server.err" &
pids+=("$!")
for ((attempt=0; attempt<100; attempt++)); do
    if grep -q '^admin invite: .' "$OUT/server.out"; then break; fi
    sleep 0.1
done
require_running "${pids[0]}" "the server" "$OUT"
cli() {
    local who=$1
    shift
    XDG_DATA_HOME="$OUT/$who" "$BIN/hearth-cli" "$URL" "$@"
}
printf 'password123\n' >"$OUT/pw"
cli ann --password-file "$OUT/pw" register ann "$(sed -n 's/^admin invite: //p' "$OUT/server.out")" --device Desktop >/dev/null
club=$(cli ann create-community Club | python3 -c 'import json,sys; print(json.load(sys.stdin)["id"])')
cli ann create-channel "$club" Lounge --kind voice >/dev/null
for who in ben cam; do
    invite=$(cli ann invite "$club" | python3 -c 'import json,sys; print(json.load(sys.stdin)["code"])')
    cli "$who" --password-file "$OUT/pw" register "$who" "$invite" --device Desktop >/dev/null
done
unset WAYLAND_DISPLAY
export XDG_SESSION_TYPE=x11 SDL_VIDEODRIVER=x11 SDL_RENDER_DRIVER=software
clang-19 -std=c23 -Wall -Wextra -Werror "$ROOT/tools/screen-window-test.c" \
    "$ROOT/pkg/call/native_screen.c" "$ROOT/pkg/call/native_portal.c" -lxcb -o "$BIN/screen-window-test"
for person in ann:440 ben:880 cam:660; do
    who=${person%:*}
    start_display "$OUT/display-$who"
    displays+=("$DISPLAY_NAME")
    pids+=("$DISPLAY_PID")
    export DISPLAY="$DISPLAY_NAME"
    if [[ $who == ann ]]; then "$BIN/screen-window-test"; fi
    ffmpeg -loglevel error -f lavfi -i "sine=frequency=${person#*:}:sample_rate=48000:duration=90" \
        -af volume=2 -f s16le "$OUT/$who.in"
    if [[ $who != cam ]]; then
        title=Aurora
        colors="c0=0x05253c:c1=0x008baa:c2=0x43edd8"
        if [[ $who == ben ]]; then
            title=Sunset
            colors="c0=0x48152a:c1=0xe3421a:c2=0xffb44d"
        fi
        ffplay -loglevel error -an -window_title "$title" -f lavfi \
            "gradients=s=960x540:r=15:$colors:n=3:x0=80:y0=90:x1=890:y1=410:speed=0.16,drawtext=font=DejaVuSans:fontsize=84:fontcolor=white:text=$title:x=56:y=290,drawtext=font=DejaVuSansMono:fontsize=42:fontcolor=white:text='%{pts\\:hms}':x=60:y=410" \
            >"$OUT/$who.source.log" 2>&1 &
        pids+=("$!")
        timeout 8 xdotool search --sync --onlyvisible --name "^$title$" >/dev/null
    fi
    XDG_DATA_HOME="$OUT/$who" XDG_CONFIG_HOME="$OUT/$who/config" HEARTH_VOICE_BACKEND=File \
        HEARTH_VOICE_CAPTURE="$OUT/$who.in" HEARTH_VOICE_PLAYBACK="$OUT/$who.out" \
        "$BIN/hearth" "$URL" >"$OUT/$who.log" 2>&1 &
    pids+=("$!")
done
python3 "$ROOT/tools/screen-proof.py" "$OUT" "${displays[@]}"
rm -rf "$BIN"
