#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$ROOT/tools/proof-lib.sh"

fail() {
    printf 'e2e: FAIL: %s\n' "$*" >&2
    exit 1
}

WORK=$(mktemp -d "${TMPDIR:-/tmp}/hearth-e2e.XXXXXX")
BIN="$WORK/bin"
BIN_HEARTHD="$BIN/hearthd"
BIN_CLI="$BIN/hearth-cli"
BIN_WINDOW="$BIN/hearth"
build_programs "$BIN" \
    hearthd hearthd.main --release \
    hearth-cli hearth_cli.main --release \
    hearth hearth.main --release
PORT=$(free_ports 1)

SERVER_PID=""
WATCH_PID=""
SEND_LOOP_PID=""
WINDOW_PID=""
XVFB_PID=""
URL=""
DISPLAY=""

cleanup() {
    status=$?
    trap - EXIT INT TERM
    for pid in "$WATCH_PID" "$SEND_LOOP_PID" "$WINDOW_PID" "$XVFB_PID" "$SERVER_PID"; do
        [ -n "$pid" ] || continue
        kill -0 "$pid" 2>/dev/null && kill "$pid" 2>/dev/null || true
    done
    sleep 0.2
    for pid in "$WATCH_PID" "$SEND_LOOP_PID" "$WINDOW_PID" "$XVFB_PID" "$SERVER_PID"; do
        [ -n "$pid" ] || continue
        kill -0 "$pid" 2>/dev/null && kill -9 "$pid" 2>/dev/null || true
    done
    for pid in "$WATCH_PID" "$SEND_LOOP_PID" "$WINDOW_PID" "$XVFB_PID" "$SERVER_PID"; do
        [ -n "$pid" ] || continue
        wait "$pid" 2>/dev/null || true
    done
    if [ "$status" -ne 0 ]; then
        printf 'e2e: failed (exit %s); logs and screenshots are in %s\n' "$status" "$WORK" >&2
    fi
    exit "$status"
}
trap cleanup EXIT INT TERM

start_server() {
    : > "$WORK/server.log"
    "$BIN_HEARTHD" --listen "127.0.0.1:$PORT" --media-port 0 --data-dir "$WORK/data" >"$WORK/server.log" 2>&1 &
    SERVER_PID=$!
    i=0
    while [ "$i" -lt 100 ]; do
        if ! kill -0 "$SERVER_PID" 2>/dev/null; then
            cat "$WORK/server.log" >&2
            fail "hearthd exited at startup"
        fi
        if grep -q '^listening on ' "$WORK/server.log"; then
            break
        fi
        i=$((i + 1))
        sleep 0.05
    done
    grep -q '^listening on ' "$WORK/server.log" || fail "hearthd did not print its listening address"
    addr=$(sed -n 's/^listening on //p' "$WORK/server.log" | tail -1)
    URL="ws://$addr/gateway"
}

stop_server_sigterm() {
    [ -n "$SERVER_PID" ] || fail "no server running"
    kill -TERM "$SERVER_PID" 2>/dev/null || fail "could not signal hearthd"
    status=0
    wait "$SERVER_PID" 2>/dev/null || status=$?
    SERVER_PID=""
    [ "$status" -eq 0 ] || fail "hearthd did not exit 0 on SIGTERM (got $status)"
}

cli() {
    "$BIN_CLI" "$URL" "$@"
}

register_user() {
    name=$1
    invite=$2
    state=$3
    password=$4
    printf '%s\n' "$password" | cli --state "$state" register "$name" "$invite" >"$WORK/last.out" 2>"$WORK/last.err" || {
        cat "$WORK/last.err" >&2
        fail "could not register $name"
    }
}

extract_id() {
    sed -n 's/.*"id":"\([^"]*\)".*/\1/p' "$1" | head -1
}

wait_for_file_text() {
    file=$1
    text=$2
    max=$3
    i=0
    while [ "$i" -lt "$max" ]; do
        if [ -f "$file" ] && grep -F -q -- "$text" "$file"; then
            return 0
        fi
        i=$((i + 1))
        sleep 0.2
    done
    return 1
}

start_server
INVITE=$(sed -n 's/^admin invite: //p' "$WORK/server.log" | head -1)
[ -n "$INVITE" ] || fail "hearthd printed no admin invite"
printf 'e2e: server %s\n' "$URL"

ANN="$WORK/ann.state"
BEN="$WORK/ben.state"
CHARLIE="$WORK/charlie.state"
DAVE="$WORK/dave.state"

register_user ann "$INVITE" "$ANN" "password-ann-1"
cli --state "$ANN" create-community Club >"$WORK/community.json" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "create-community failed"; }
COMMUNITY=$(extract_id "$WORK/community.json")
[ -n "$COMMUNITY" ] || fail "create-community returned no id"
cli --state "$ANN" channels >"$WORK/channels.jsonl" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "channels failed"; }
CHANNEL=$(sed -n '1s/.*"id":"\([^"]*\)".*/\1/p' "$WORK/channels.jsonl")
[ -n "$CHANNEL" ] || fail "could not find the community channel"

cli --state "$ANN" invite Club --uses 2 >"$WORK/invite.json" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "invite failed"; }
BEN_INVITE=$(sed -n 's/.*"code":"\([^"]*\)".*/\1/p' "$WORK/invite.json")
[ -n "$BEN_INVITE" ] || fail "invite returned no code"
register_user ben "$BEN_INVITE" "$BEN" "password-ben-1"

cli --state "$ANN" send "$CHANNEL" "hello from ann e2e" >"$WORK/ann-msg.json" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "ann send failed"; }
ROOT_ID=$(extract_id "$WORK/ann-msg.json")
[ -n "$ROOT_ID" ] || fail "ann send returned no message id"
cli --state "$BEN" send "$CHANNEL" "hello from ben e2e" >"$WORK/ben-msg.json" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "ben send failed"; }

cli --state "$ANN" read "$CHANNEL" --limit 50 >"$WORK/read-ann.jsonl" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "ann read failed"; }
grep -F -q 'hello from ann e2e' "$WORK/read-ann.jsonl" || fail "ann cannot read ann's message"
grep -F -q 'hello from ben e2e' "$WORK/read-ann.jsonl" || fail "ann cannot read ben's message"
cli --state "$BEN" read "$CHANNEL" --limit 50 >"$WORK/read-ben.jsonl" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "ben read failed"; }
grep -F -q 'hello from ann e2e' "$WORK/read-ben.jsonl" || fail "ben cannot read ann's message"
grep -F -q 'hello from ben e2e' "$WORK/read-ben.jsonl" || fail "ben cannot read ben's message"

cli --state "$ANN" reply "$CHANNEL" "$ROOT_ID" "thread reply e2e" >"$WORK/reply.json" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "reply failed"; }
raw_history=$(printf '{"n":1,"op":{"t":"History","channel":"%s","thread":"%s","limit":50}}' "$CHANNEL" "$ROOT_ID")
cli --state "$ANN" raw "$raw_history" >"$WORK/thread.json" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "thread history failed"; }
grep -F -q 'thread reply e2e' "$WORK/thread.json" || fail "thread reply is missing from thread history"

cli --state "$BEN" watch >"$WORK/watch.jsonl" 2>"$WORK/watch.err" &
WATCH_PID=$!
sleep 1
cli --state "$ANN" send "$CHANNEL" "watch-live-message e2e" >"$WORK/watch-sent.json" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "send while watching failed"; }
wait_for_file_text "$WORK/watch.jsonl" 'watch-live-message e2e' 50 || fail "watch did not receive the live event"
kill "$WATCH_PID" 2>/dev/null || true
wait "$WATCH_PID" 2>/dev/null || true
WATCH_PID=""
printf 'e2e: cli flow ok\n'

stop_server_sigterm
start_server
cli --state "$ANN" whoami >"$WORK/whoami.json" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "login did not survive restart"; }
grep -F -q '"name":"ann"' "$WORK/whoami.json" || fail "wrong login after restart"
cli --state "$ANN" read "$CHANNEL" --limit 50 >"$WORK/restart-read.jsonl" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "read after restart failed"; }
grep -F -q 'hello from ann e2e' "$WORK/restart-read.jsonl" || fail "message did not survive restart"
grep -F -q 'hello from ben e2e' "$WORK/restart-read.jsonl" || fail "ben message did not survive restart"
cli --state "$ANN" raw "$raw_history" >"$WORK/restart-thread.json" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "thread after restart failed"; }
grep -F -q 'thread reply e2e' "$WORK/restart-thread.json" || fail "thread reply did not survive restart"

: > "$WORK/acked.log"
(
    i=0
    while [ "$i" -lt 80 ]; do
        body="crash-ack-$i"
        if "$BIN_CLI" "$URL" --state "$BEN" send "$CHANNEL" "$body" >/dev/null 2>/dev/null; then
            printf '%s\n' "$body" >> "$WORK/acked.log"
        fi
        i=$((i + 1))
    done
) &
SEND_LOOP_PID=$!
i=0
while [ "$(wc -l < "$WORK/acked.log")" -lt 2 ]; do
    kill -0 "$SEND_LOOP_PID" 2>/dev/null || fail "send loop ended before the crash"
    i=$((i + 1))
    [ "$i" -lt 200 ] || fail "no acknowledged messages before the crash"
    sleep 0.05
done
sleep 0.05
kill -KILL "$SERVER_PID" 2>/dev/null || fail "could not SIGKILL hearthd"
wait "$SERVER_PID" 2>/dev/null || true
SERVER_PID=""
kill "$SEND_LOOP_PID" 2>/dev/null || true
wait "$SEND_LOOP_PID" 2>/dev/null || true
SEND_LOOP_PID=""
start_server
cli --state "$ANN" read "$CHANNEL" --limit 100 >"$WORK/crash-read.jsonl" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "read after SIGKILL failed"; }
[ -s "$WORK/acked.log" ] || fail "no messages were acknowledged before the crash"
while IFS= read -r body; do
    grep -F -q "\"body\":\"$body\"" "$WORK/crash-read.jsonl" || fail "acknowledged message missing after SIGKILL: $body"
done < "$WORK/acked.log"
printf 'e2e: restart and crash durability ok (%s acknowledged)\n' "$(wc -l < "$WORK/acked.log" | tr -d ' ')"

if printf 'wrong-password-1\n' | cli --state "$WORK/bad.state" login ann >"$WORK/wrong.out" 2>"$WORK/wrong.err"; then
    fail "wrong password was accepted"
fi
grep -F -q 'wrong name or password' "$WORK/wrong.err" || fail "wrong password error was not clear: $(cat "$WORK/wrong.err")"

cli --state "$ANN" invite Club --uses 1 >"$WORK/once.json" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "single-use invite failed"; }
ONCE=$(sed -n 's/.*"code":"\([^"]*\)".*/\1/p' "$WORK/once.json")
[ -n "$ONCE" ] || fail "single-use invite returned no code"
register_user charlie "$ONCE" "$CHARLIE" "password-charlie-1"
if printf 'password-dave-1\n' | cli --state "$DAVE" register dave "$ONCE" >"$WORK/used.out" 2>"$WORK/used.err"; then
    fail "used-up invite was accepted"
fi
grep -F -q 'no such invite' "$WORK/used.err" || fail "used-up invite error was not clear: $(cat "$WORK/used.err")"

BEN_ID=$(cli --state "$BEN" whoami | python3 -c 'import json,sys; print(json.load(sys.stdin)["id"])')
CHARLIE_ID=$(cli --state "$CHARLIE" whoami | python3 -c 'import json,sys; print(json.load(sys.stdin)["id"])')
GROUP=$(cli --state "$ANN" raw "{\"n\":1,\"op\":{\"t\":\"OpenDirect\",\"users\":[\"$BEN_ID\",\"$CHARLIE_ID\"],\"name\":\"Coverage\"}}" |
    python3 -c 'import json,sys; print(json.load(sys.stdin)["answer"]["id"])')
cli --state "$ANN" send "$GROUP" "all group members" >/dev/null
cli --state "$CHARLIE" read "$GROUP" --limit 5 | grep -Fq '"body":"all group members"' || fail "charlie cannot read the first group message"
cli --state "$CHARLIE" raw '{"n":1,"op":{"t":"Logout"}}' >/dev/null
cli --state "$ANN" send "$GROUP" "confirmed group members" >"$WORK/group-send.json" 2>"$WORK/group-send.err" || {
    cat "$WORK/group-send.err" >&2
    fail "a signed-out group member blocked the send"
}
python3 - "$WORK/group-send.json" "$WORK/group-send.err" "$GROUP" "$CHARLIE_ID" <<'PY'
import json, sys
result, notices, group, charlie = sys.argv[1:]
with open(result) as f:
    assert json.load(f)["channel"] == group
with open(notices) as f:
    rows = [json.loads(line) for line in f if line.startswith("{")]
    notice, = (row for row in rows if row["notice"] == "group_no_confirmed_device")
    assert notice["channel"] == group and notice["users"] == [charlie]
PY
cli --state "$BEN" read "$GROUP" --limit 5 | grep -Fq '"body":"confirmed group members"' || fail "ben cannot read the partial group send"
printf 'e2e: partial private group delivery names the signed-out member\n'

cli --state "$ANN" create-channel Club secret --private >"$WORK/private.json" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "create private channel failed"; }
PRIVATE=$(extract_id "$WORK/private.json")
[ -n "$PRIVATE" ] || fail "private channel returned no id"
if cli --state "$BEN" read "$PRIVATE" --limit 10 >"$WORK/private.out" 2>"$WORK/private.err"; then
    fail "a non-member read a private channel"
fi
grep -qiE 'not found|NotFound|no such channel' "$WORK/private.err" || fail "private channel refusal was not clear: $(cat "$WORK/private.err")"
printf 'e2e: refusals ok\n'

if command -v Xvfb >/dev/null 2>&1 && command -v xdotool >/dev/null 2>&1; then
    start_display "$WORK/display"
    XVFB_PID=$DISPLAY_PID
    export DISPLAY="$DISPLAY_NAME"
    cli --state "$ANN" create-channel Club window >"$WORK/window-channel.json" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "create window channel failed"; }
    WINDOW_CHANNEL=$(extract_id "$WORK/window-channel.json")
    [ -n "$WINDOW_CHANNEL" ] || fail "window channel returned no id"

    XDG_DATA_HOME="$WORK/window-data" XDG_CONFIG_HOME="$WORK/window-config" "$BIN_WINDOW" "$URL" >"$WORK/window.log" 2>&1 &
    WINDOW_PID=$!
    i=0
    while [ "$i" -lt 50 ]; do
        kill -0 "$WINDOW_PID" 2>/dev/null || { cat "$WORK/window.log" >&2; fail "window exited before opening"; }
        if xdotool search --onlyvisible --name '^Hearth$' >/dev/null 2>&1; then
            break
        fi
        i=$((i + 1))
        sleep 0.1
    done
    xdotool search --onlyvisible --name '^Hearth$' >/dev/null 2>&1 || fail "window did not open"
    sleep 0.5
    import -window root "$WORK/window-01-door.png"

    xdotool mousemove 610 280 click 1
    sleep 0.2
    xdotool type --delay 20 ann
    xdotool key Tab
    sleep 0.2
    xdotool type --delay 20 password-ann-1
    sleep 0.2
    xdotool key Return
    sleep 2.5
    xdotool key ctrl+k
    sleep 0.3
    xdotool type --delay 20 window
    sleep 0.2
    xdotool key Return
    sleep 1
    import -window root "$WORK/window-02-channel.png"

    cli --state "$ANN" send "$WINDOW_CHANNEL" "window sees this CLI message e2e" >"$WORK/window-cli-sent.json" 2>"$WORK/last.err" || { cat "$WORK/last.err" >&2; fail "CLI send while window open failed"; }
    sleep 1.5
    import -window root "$WORK/window-03-message-from-cli.png"

    xdotool mousemove 600 680 click 1
    sleep 0.2
    xdotool type --delay 20 "Typed in the window e2e"
    sleep 0.2
    xdotool key Return
    seen=0
    i=0
    while [ "$i" -lt 50 ]; do
        cli --state "$BEN" read "$WINDOW_CHANNEL" --limit 20 >"$WORK/window-read.jsonl" 2>/dev/null || true
        if grep -F -q 'Typed in the window e2e' "$WORK/window-read.jsonl"; then
            seen=1
            break
        fi
        i=$((i + 1))
        sleep 0.2
    done
    [ "$seen" -eq 1 ] || fail "message typed in the window never reached the CLI"
    sleep 0.5
    import -window root "$WORK/window-04-typed.png"

    stop_server_sigterm
    sleep 1.5
    import -window root "$WORK/window-05-reconnecting.png"
    start_server
    sleep 3
    import -window root "$WORK/window-06-reconnected.png"

    xdotool mousemove 600 680 click 1
    sleep 0.2
    xdotool type --delay 20 "Reconnected window message e2e"
    sleep 0.2
    xdotool key Return
    seen=0
    i=0
    while [ "$i" -lt 60 ]; do
        cli --state "$BEN" read "$WINDOW_CHANNEL" --limit 20 >"$WORK/window-read2.jsonl" 2>/dev/null || true
        if grep -F -q 'Reconnected window message e2e' "$WORK/window-read2.jsonl"; then
            seen=1
            break
        fi
        i=$((i + 1))
        sleep 0.2
    done
    [ "$seen" -eq 1 ] || fail "window did not reconnect and send after the server restart"
    sleep 0.5
    import -window root "$WORK/window-07-after-reconnect.png"

    kill "$WINDOW_PID" 2>/dev/null || true
    wait "$WINDOW_PID" 2>/dev/null || true
    WINDOW_PID=""
    kill "$XVFB_PID" 2>/dev/null || true
    wait "$XVFB_PID" 2>/dev/null || true
    XVFB_PID=""
    unset DISPLAY
    printf 'e2e: window flow ok\n'
else
    printf 'e2e: Xvfb or xdotool not found; skipped the window flow\n'
fi

rm -rf "$BIN"
printf 'e2e: PASS; artifacts in %s\n' "$WORK"
