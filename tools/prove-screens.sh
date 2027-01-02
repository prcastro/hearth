#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/tools/proof-lib.sh"
people=(ann:440 ben:880 cam:660)
if [[ $# == 1 && $1 == --four ]]; then
    people+=(dee:330 eve:550)
elif [[ $# != 0 ]]; then
    echo "usage: tools/prove-screens.sh [--four]" >&2
    exit 2
fi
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
mkdir "$OUT"/{server,ann}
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
for person in "${people[@]:1}"; do
    who=${person%:*}
    mkdir "$OUT/$who"
    invite=$(cli ann invite "$club" | python3 -c 'import json,sys; print(json.load(sys.stdin)["code"])')
    cli "$who" --password-file "$OUT/pw" register "$who" "$invite" --device Desktop >/dev/null
done
unset WAYLAND_DISPLAY
export XDG_SESSION_TYPE=x11 SDL_VIDEODRIVER=x11 SDL_RENDER_DRIVER=software LP_NUM_THREADS=2
clang-19 -std=c23 -Wall -Wextra -Werror -I"$ROOT/pkg/call/native/include" "$ROOT/tools/screen-window-test.c" \
    "$ROOT/pkg/call/native_screen.c" "$ROOT/pkg/call/native_portal.c" -lxcb -o "$BIN/screen-window-test"
for person in "${people[@]}"; do
    who=${person%:*}
    start_display "$OUT/display-$who"
    displays+=("$DISPLAY_NAME")
    pids+=("$DISPLAY_PID")
    export DISPLAY="$DISPLAY_NAME"
    if [[ $who == ann ]]; then "$BIN/screen-window-test"; fi
    ffmpeg -loglevel error -f lavfi -i "sine=frequency=${person#*:}:sample_rate=48000:duration=90" \
        -af volume=2 -f s16le "$OUT/$who.in"
    if [[ $who != cam || ${#people[@]} == 5 ]]; then
        case "$who" in
            ann)
                title=Aurora
                colors="c0=0x05253c:c1=0x008baa:c2=0x43edd8" ;;
            ben)
                title=Sunset
                colors="c0=0x48152a:c1=0xe3421a:c2=0xffb44d" ;;
            cam)
                title=Forest
                colors="c0=0x0a3005:c1=0x1cb100:c2=0x48ff73" ;;
            dee)
                title=Twilight
                colors="c0=0x2e0744:c1=0x7613cc:c2=0xd974ff" ;;
            eve)
                title=Sky
                colors="c0=0x181a44:c1=0x3456de:c2=0x8ddded" ;;
        esac
        ffplay -loglevel error -an -window_title "$title" -f lavfi \
            "gradients=s=960x540:r=15:$colors:n=3:x0=80:y0=90:x1=890:y1=410:speed=0.16,drawtext=font=DejaVuSans:fontsize=84:fontcolor=white:text=$title:x=56:y=290,drawtext=font=DejaVuSansMono:fontsize=42:fontcolor=white:text='%{pts\\:hms}':x=60:y=410" \
            >"$OUT/$who.source.log" 2>&1 &
        pids+=("$!")
        timeout 8 xdotool search --sync --onlyvisible --name "^$title$" >/dev/null
    fi
    keep_test_tones "$OUT/$who/config"
    XDG_DATA_HOME="$OUT/$who" XDG_CONFIG_HOME="$OUT/$who/config" HEARTH_VOICE_BACKEND=File \
        HEARTH_VOICE_CAPTURE="$OUT/$who.in" HEARTH_VOICE_PLAYBACK="$OUT/$who.out" \
        "$BIN/hearth" "$URL" >"$OUT/$who.log" 2>&1 &
    pids+=("$!")
done
python3 "$ROOT/tools/screen-proof.py" "$OUT" "${displays[@]}"
rm -rf "$BIN"
