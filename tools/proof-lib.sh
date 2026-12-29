build_programs() {
    proof_bin=$1
    shift
    PATH="$HOME/.blood/toolchains/v0.0.25:$PATH"
    export PATH
    BLOOD_CC=${BLOOD_CC:-$ROOT/tools/cc}
    export BLOOD_CC
    mkdir -p "$proof_bin"
    while [ "$#" -gt 0 ]; do
        case "$2" in
            hearth.main | hearth_demo.main) "$ROOT/tools/audio-libs.sh" linux ;;
        esac
        (cd "$ROOT" && timeout 300 blood build "$2" "$3" -o "$proof_bin/$1" >/dev/null)
        shift 3
    done
}

free_ports() {
    python3 -c '
import socket, sys
held = []
while len(held) < int(sys.argv[1]):
    tcp = socket.create_server(("127.0.0.1", 0))
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    held.append((tcp, udp))
    try:
        udp.bind(("0.0.0.0", tcp.getsockname()[1]))
    except OSError:
        held.pop()
print(*[tcp.getsockname()[1] for tcp, _ in held])
' "$1"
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
