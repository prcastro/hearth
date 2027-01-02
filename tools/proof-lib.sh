build_programs() {
    proof_bin=$1
    shift
    PATH="$HOME/.blood/toolchains/v0.0.25:$PATH"
    export PATH
    BLOOD_CC=${BLOOD_CC:-$ROOT/tools/cc}
    export BLOOD_CC
    mkdir -p "$proof_bin"
    set -- proof proof.main --release "$@"
    while [ "$#" -gt 0 ]; do
        case "$2" in
            hearth.main | hearth_demo.main) "$ROOT/tools/audio-libs.sh" linux ;;
        esac
        (cd "$ROOT" && timeout 300 blood build "$2" "$3" -o "$proof_bin/$1" >/dev/null)
        shift 3
    done
}

free_ports() {
    "$proof_bin/proof" ports "$1"
}

point_at() {
    point=$("$proof_bin/proof" position "$1")
    xdotool mousemove $point
}

click_at() {
    point_at "$1"
    xdotool click 1
}

make_tone() {
    ffmpeg -loglevel error -f lavfi -i "sine=frequency=$2:sample_rate=48000:duration=$3" \
        -af volume=2 -f s16le "$1"
}

json_field() {
    jq -ers "if length == 1 then .[0].$1 else error(\"expected one JSON value, not \(length)\") end"
}

check_json() {
    claim=$1
    shift
    if ! jq -es "$@" >/dev/null; then
        printf 'FAIL %s\n' "$claim" >&2
        exit 1
    fi
}

require_running() {
    if ! kill -0 "$1" 2>/dev/null; then
        printf 'FAIL %s stopped at startup; logs are in %s\n' "$2" "$3" >&2
        exit 1
    fi
}

start_display() {
    Xvfb -displayfd 3 -screen 0 1100x720x24 3>"$1" >/dev/null 2>&1 &
    DISPLAY_PID=$!
    tries=0
    while [ ! -s "$1" ]; do
        tries=$((tries + 1))
        if [ "$tries" -gt 100 ] || ! kill -0 "$DISPLAY_PID" 2>/dev/null; then
            kill "$DISPLAY_PID" 2>/dev/null || true
            printf '%s\n' "FAIL Xvfb did not start" >&2
            exit 1
        fi
        sleep 0.1
    done
    DISPLAY_NAME=":$(cat "$1")"
}

keep_test_tones() {
    mkdir -p "$1/hearth"
    printf '%s\n' '{"noise_suppression":false}' >"$1/hearth/voice.json"
}
