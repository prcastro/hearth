#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/tools/proof-lib.sh"
if [[ $# != 0 ]]; then
    echo "usage: tools/prove-cameras.sh" >&2
    exit 2
fi
OUT=$(mktemp -d "${TMPDIR:-/tmp}/hearth-cameras.XXXXXX")
echo "proof files: $OUT"
BIN="$OUT/bin"
mkdir -p "$BIN"
export PATH="$HOME/.blood/toolchains/v0.0.25:$PATH"
export BLOOD_CC="${BLOOD_CC:-$ROOT/tools/cc}"
"$ROOT/tools/audio-libs.sh" linux >/dev/null
(cd "$ROOT" && timeout 300 "$ROOT/tools/build-gui.sh" "$BIN/hearth" --test-camera >/dev/null)
(cd "$ROOT" && timeout 300 blood build hearthd.main --release -o "$BIN/hearthd" >/dev/null)
(cd "$ROOT" && timeout 300 blood build hearth_cli.main --release -o "$BIN/hearth-cli" >/dev/null)
read -r PORT MEDIA < <(free_ports 2)
URL="ws://127.0.0.1:$PORT/gateway"
pids=()
displays=()
declare -A app_pid
cleanup() {
    for pid in "${pids[@]}"; do kill "$pid" 2>/dev/null || true; done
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
export XDG_SESSION_TYPE=x11 SDL_VIDEODRIVER=x11 SDL_RENDER_DRIVER=software LP_NUM_THREADS=2
for person in ann:440 ben:880 cam:660; do
    who=${person%:*}
    start_display "$OUT/display-$who"
    displays+=("$DISPLAY_NAME")
    pids+=("$DISPLAY_PID")
    export DISPLAY="$DISPLAY_NAME"
    ffmpeg -loglevel error -f lavfi -i "sine=frequency=${person#*:}:sample_rate=48000:duration=90" \
        -af volume=2 -f s16le "$OUT/$who.in"
    if [[ $who == ann || $who == ben ]]; then
        if [[ $who == ann ]]; then
            title=Aurora
            colors="c0=0x05253c:c1=0x008baa:c2=0x43edd8"
        else
            title=Sunset
            colors="c0=0x48152a:c1=0xe3421a:c2=0xffb44d"
        fi
        ffplay -loglevel error -an -window_title "$title" -f lavfi \
            "gradients=s=960x540:r=15:$colors:n=3:x0=80:y0=90:x1=890:y1=410:speed=0.16,drawtext=font=DejaVuSans:fontsize=84:fontcolor=white:text=$title:x=56:y=290,drawtext=font=DejaVuSansMono:fontsize=42:fontcolor=white:text='%{pts\\:hms}':x=60:y=410" \
            >"$OUT/$who.source.log" 2>&1 &
        pids+=("$!")
        timeout 8 xdotool search --sync --onlyvisible --name "^$title$" >/dev/null
    fi
    camera_mode=1
    if [[ $who == ben ]]; then camera_mode=2; fi
    keep_test_tones "$OUT/$who/config"
    XDG_DATA_HOME="$OUT/$who" XDG_CONFIG_HOME="$OUT/$who/config" HEARTH_VOICE_BACKEND=File \
        HEARTH_VOICE_CAPTURE="$OUT/$who.in" HEARTH_VOICE_PLAYBACK="$OUT/$who.out" \
        HEARTH_CAMERA_TEST="$camera_mode" \
        "$BIN/hearth" "$URL" >"$OUT/$who.log" 2>&1 &
    app_pid[$who]=$!
    pids+=("$!")
done
python3 "$ROOT/tools/camera-proof.py" "$OUT" "${displays[@]}" \
    "${app_pid[ann]}" "${app_pid[ben]}" "${app_pid[cam]}"
rm -rf "$BIN"
