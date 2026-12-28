set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
SOURCE_HEARTHD="$ROOT/bin/hearthd"
SOURCE_CLI="$ROOT/bin/hearth-cli"
PIDS=""

if [ ! -x "$SOURCE_HEARTHD" ] || [ ! -x "$SOURCE_CLI" ]; then
    printf '%s\n' "build release binaries first: tools/build.sh --release" >&2
    exit 1
fi

RUN=$(mktemp -d "${TMPDIR:-/tmp}/hearth-fleet.XXXXXX")
mkdir -p "$RUN/bin"
cp "$SOURCE_HEARTHD" "$RUN/bin/hearthd"
cp "$SOURCE_CLI" "$RUN/bin/hearth-cli"
HEARTHD="$RUN/bin/hearthd"
CLI="$RUN/bin/hearth-cli"

cleanup() {
    for pid in $PIDS; do
        if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
            kill -TERM "$pid" 2>/dev/null || true
        fi
    done
    wait 2>/dev/null || true
    rm -rf "$RUN"
}
trap cleanup EXIT HUP INT TERM

fail() {
    printf '%s\n' "fleet-run FAIL: $*" >&2
    exit 1
}

free_port() {
    python3 - <<'PY'
import socket
s = socket.socket()
s.bind(("127.0.0.1", 0))
print(s.getsockname()[1])
s.close()
PY
}

json_field() {
    python3 -c 'import json,sys; print(json.load(sys.stdin)[sys.argv[1]])' "$1"
}

wait_for() {
    file=$1
    needle=$2
    limit=${3:-15}
    i=0
    while [ "$i" -lt $((limit * 10)) ]; do
        if [ -f "$file" ] && grep -q "$needle" "$file" 2>/dev/null; then
            return 0
        fi
        sleep 0.1
        i=$((i + 1))
    done
    return 1
}

wait_online() {
    limit=${1:-20}
    i=0
    while [ "$i" -lt $((limit * 5)) ]; do
        if out=$("$CLI" "$HUB_URL" --state "$RUN/hub.state" servers 2>/dev/null); then
            if printf '%s\n' "$out" | python3 -c 'import json,sys; rows=[json.loads(x) for x in sys.stdin if x.strip()]; sys.exit(0 if len(rows)==2 and all(r["online"] for r in rows) else 1)'; then
                return 0
            fi
        fi
        sleep 0.2
        i=$((i + 1))
    done
    return 1
}

start_hub() {
    "$HEARTHD" --config "$RUN/hub.conf" >> "$RUN/hub.log" 2>&1 &
    echo $!
}

start_node() {
    name=$1
    "$HEARTHD" --config "$RUN/$name.conf" >> "$RUN/$name.log" 2>&1 &
    echo $!
}

stop_pid() {
    pid=$1
    if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
        kill -TERM "$pid"
        wait "$pid" 2>/dev/null || true
    fi
}

fingerprint() {
    printf '%s\n' "$1" >> "$RUN/assertions.log"
}

printf 'release binaries: hearthd %s bytes, hearth-cli %s bytes\n' "$(wc -c < "$HEARTHD" | tr -d ' ')" "$(wc -c < "$CLI" | tr -d ' ')"
printf 'password123\n' > "$RUN/password"
printf 'password123\n' > "$RUN/password2"

RH=$(free_port); RN=$(free_port)
printf 'mode = hub\nname = RetryHub\nlisten = 127.0.0.1:%s\nmedia_port = 0\ndata_dir = %s/retry-hub-data\nallow_plain = true\n' "$RH" "$RUN" > "$RUN/retry-hub.conf"
"$HEARTHD" --config "$RUN/retry-hub.conf" > "$RUN/retry-hub.log" 2>&1 &
retry_hub=$!
PIDS="$PIDS $retry_hub"
wait_for "$RUN/retry-hub.log" "admin invite:" 10 || fail "retry hub start"
retry_invite=$(sed -n 's/.*admin invite: \([^ ]*\).*/\1/p' "$RUN/retry-hub.log" | head -1)
"$CLI" "ws://127.0.0.1:$RH/gateway" --state "$RUN/retry-hub.state" --password-file "$RUN/password" register admin "$retry_invite" > "$RUN/retry-register.json"
"$CLI" "ws://127.0.0.1:$RH/gateway" --state "$RUN/retry-hub.state" add-server retry-node > "$RUN/retry-add.json"
retry_token=$(json_field token < "$RUN/retry-add.json")
retry_id=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["server"]["id"])' "$RUN/retry-add.json")
stop_pid "$retry_hub"
python3 - "$RUN/retry-hub-data/hearth.db" "$retry_id" <<'PY'
import hashlib, sqlite3, sys
con = sqlite3.connect(sys.argv[1])
con.execute("update fleet_servers set token_hash=? where id=?", (hashlib.sha256(b"wrong").hexdigest(), int(sys.argv[2])))
con.commit()
con.close()
PY
"$HEARTHD" --config "$RUN/retry-hub.conf" > "$RUN/retry-hub.log" 2>&1 &
retry_hub=$!
PIDS="$PIDS $retry_hub"
wait_for "$RUN/retry-hub.log" "listening on" 10 || fail "retry hub restart"
printf 'mode = node\nname = RetryNode\nlisten = 127.0.0.1:%s\nmedia_port = 0\ndata_dir = %s/retry-node-data\nhub_address = ws://127.0.0.1:%s/gateway\nhub_token = %s\npublic_address = ws://127.0.0.1:%s/gateway\n' "$RN" "$RUN" "$RH" "$retry_token" "$RN" > "$RUN/retry-node.conf"
"$HEARTHD" --config "$RUN/retry-node.conf" > "$RUN/retry-node.log" 2>&1 &
retry_node=$!
PIDS="$PIDS $retry_node"
wait_for "$RUN/retry-node.log" "listening on" 10 || fail "retry node start"
wait_for "$RUN/retry-node.log" "hub refused announce" 10 || fail "expected refused announce"
python3 - "$RUN/retry-hub-data/hearth.db" "$retry_id" "$retry_token" <<'PY'
import hashlib, sqlite3, sys
con = sqlite3.connect(sys.argv[1])
con.execute("update fleet_servers set token_hash=? where id=?", (hashlib.sha256(sys.argv[3].encode()).hexdigest(), int(sys.argv[2])))
con.commit()
con.close()
PY
recovered=0
i=0
while [ "$i" -lt 100 ]; do
    if kill -0 "$retry_node" 2>/dev/null && "$CLI" "ws://127.0.0.1:$RH/gateway" --state "$RUN/retry-hub.state" servers 2>/dev/null | grep -q '"online":true'; then
        recovered=1
        break
    fi
    sleep 0.2
    i=$((i + 1))
done
[ "$recovered" -eq 1 ] || fail "node did not recover after refused token"
printf '%s\n' "ok: refused announce recovered without restarting the node"
stop_pid "$retry_node"
stop_pid "$retry_hub"
forget_out=$("$HEARTHD" --forget-hub --data-dir "$RUN/retry-node-data")
printf '%s\n' "$forget_out" | grep -q "forgot hub key" || fail "forget-hub output"
printf '%s\n' "ok: --forget-hub prints one line"

HUB=$(free_port); NA=$(free_port); NB=$(free_port)
HUB_URL="ws://127.0.0.1:$HUB/gateway"
NODE_A_URL="ws://127.0.0.1:$NA/gateway"
NODE_B_URL="ws://127.0.0.1:$NB/gateway"
printf 'mode = hub\nname = FleetHub\nlisten = 127.0.0.1:%s\nmedia_port = 0\ndata_dir = %s/hub-data\nallow_plain = true\n' "$HUB" "$RUN" > "$RUN/hub.conf"
hub=$(start_hub)
PIDS="$PIDS $hub"
wait_for "$RUN/hub.log" "admin invite:" 10 || fail "hub start"
hub_invite=$(sed -n 's/.*admin invite: \([^ ]*\).*/\1/p' "$RUN/hub.log" | head -1)
"$CLI" "$HUB_URL" --state "$RUN/hub.state" --password-file "$RUN/password" register admin "$hub_invite" > "$RUN/admin.json"
hub_community=$("$CLI" "$HUB_URL" --state "$RUN/hub.state" create-community Fleet | json_field id)
hub_invite_code=$("$CLI" "$HUB_URL" --state "$RUN/hub.state" invite "$hub_community" | json_field code)
bob_hub_state="$RUN/bob-hub.state"
"$CLI" "$HUB_URL" --state "$bob_hub_state" --password-file "$RUN/password" register bob "$hub_invite_code" > "$RUN/bob.json"
bob_id=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["id"])' "$RUN/bob.json")
for name in node-a node-b; do
    "$CLI" "$HUB_URL" --state "$RUN/hub.state" add-server "$name" > "$RUN/$name-server.json"
done
token_a=$(json_field token < "$RUN/node-a-server.json")
token_b=$(json_field token < "$RUN/node-b-server.json")
printf 'mode = node\nname = NodeA\nlisten = 127.0.0.1:%s\nmedia_port = 0\ndata_dir = %s/node-a-data\nhub_address = %s\nhub_token = %s\npublic_address = %s\n' "$NA" "$RUN" "$HUB_URL" "$token_a" "$NODE_A_URL" > "$RUN/node-a.conf"
printf 'mode = node\nname = NodeB\nlisten = 127.0.0.1:%s\nmedia_port = 0\ndata_dir = %s/node-b-data\nhub_address = %s\nhub_token = %s\npublic_address = %s\n' "$NB" "$RUN" "$HUB_URL" "$token_b" "$NODE_B_URL" > "$RUN/node-b.conf"
node_a=$(start_node node-a)
node_b=$(start_node node-b)
PIDS="$PIDS $node_a $node_b"
wait_for "$RUN/node-a.log" "listening on" 10 || fail "node A start"
wait_for "$RUN/node-b.log" "listening on" 10 || fail "node B start"
wait_online 20 || fail "nodes did not come online"
node_a_invite=$(sed -n 's/.*admin invite: \([^ ]*\).*/\1/p' "$RUN/node-a.log" | head -1)
"$CLI" "$NODE_A_URL" --state "$RUN/localadmin.state" --password-file "$RUN/password2" register localadmin "$node_a_invite" > "$RUN/localadmin.json"
local_community=$("$CLI" "$NODE_A_URL" --state "$RUN/localadmin.state" create-community Local | json_field id)
local_channel=$("$CLI" "$NODE_A_URL" --state "$RUN/localadmin.state" create-channel "$local_community" general | json_field id)
local_invite=$("$CLI" "$NODE_A_URL" --state "$RUN/localadmin.state" invite "$local_community" | json_field code)
"$CLI" "$NODE_A_URL" --state "$RUN/localuser.state" --password-file "$RUN/password" register localuser "$local_invite" > "$RUN/localuser.json"
localuser_id=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["id"])' "$RUN/localuser.json")

"$CLI" "$HUB_URL" --state "$RUN/bob-a1.state" enter "$bob_hub_state" node-a > "$RUN/bob-a1.json"
"$CLI" "$HUB_URL" --state "$RUN/bob-a2.state" enter "$bob_hub_state" node-a > "$RUN/bob-a2.json"
"$CLI" "$HUB_URL" --state "$RUN/bob-b.state" enter "$bob_hub_state" node-b > "$RUN/bob-b.json"
"$CLI" "$NODE_A_URL" --state "$RUN/bob-a1.state" whoami > /dev/null
"$CLI" "$NODE_A_URL" --state "$RUN/bob-a2.state" whoami > /dev/null
"$CLI" "$NODE_B_URL" --state "$RUN/bob-b.state" whoami > /dev/null
printf '%s\n' "ok: enter from two devices on node A and one on node B"

"$CLI" "$HUB_URL" --state "$RUN/admin-a.state" enter "$RUN/hub.state" node-a > "$RUN/admin-a-enter.json"
"$CLI" "$NODE_A_URL" --state "$RUN/admin-a.state" whoami > /dev/null
"$CLI" "$NODE_A_URL" --state "$RUN/admin-a.state" watch > "$RUN/admin-a-watch.log" 2>&1 &
admin_node_watch=$!
PIDS="$PIDS $admin_node_watch"
"$CLI" "$NODE_A_URL" --state "$RUN/bob-a1.state" watch > "$RUN/bob-a-watch.log" 2>&1 &
bob_node_watch=$!
PIDS="$PIDS $bob_node_watch"
sleep 1
kill -0 "$admin_node_watch" 2>/dev/null || fail "hub admin node connection did not stay open"
kill -0 "$bob_node_watch" 2>/dev/null || fail "bob node connection did not stay open"
"$CLI" "$HUB_URL" --state "$RUN/hub.state" dm "$bob_id" "sealed over hub while both on node-a" > "$RUN/hub-dm.json"
hub_dm_channel=$(json_field channel < "$RUN/hub-dm.json")
"$CLI" "$HUB_URL" --state "$bob_hub_state" read "$hub_dm_channel" --limit 10 > "$RUN/hub-dm-read.jsonl"
grep -F -q '"body":"sealed over hub while both on node-a"' "$RUN/hub-dm-read.jsonl" || fail "bob could not decrypt the hub DM"
python3 - "$RUN/hub-data/hearth.db" "$hub_dm_channel" <<'PY'
import sqlite3, sys
con = sqlite3.connect(sys.argv[1])
row = con.execute("select body, sealed from messages where channel_id=? order by seq desc limit 1", (int(sys.argv[2]),)).fetchone()
assert row is not None, "hub DM message missing"
assert row[0] == "", "hub stored the DM body in plaintext"
assert len(row[1]) > 0, "hub DM message is not sealed"
con.close()
PY
kill -0 "$admin_node_watch" 2>/dev/null || fail "hub admin node connection dropped during DM"
kill -0 "$bob_node_watch" 2>/dev/null || fail "bob node connection dropped during DM"
stop_pid "$admin_node_watch"
stop_pid "$bob_node_watch"
printf '%s\n' "ok: encrypted hub DM between two people both connected to node A"

stop_pid "$node_b"
"$CLI" "$HUB_URL" --state "$RUN/hub.state" raw "{\"n\":1,\"op\":{\"t\":\"BlockPerson\",\"user\":\"$bob_id\",\"blocked\":true}}" > "$RUN/block-bob.json"
grep -q 'Done' "$RUN/block-bob.json" || fail "hub block request failed"
node_b=$(start_node node-b)
PIDS="$PIDS $node_b"
wait_for "$RUN/node-b.log" "listening on" 10 || fail "node B restart"
wait_online 20 || fail "nodes did not come online after node B restart"
sleep 1
if "$CLI" "$NODE_B_URL" --state "$RUN/bob-b.state" whoami > "$RUN/bob-after-block.out" 2>&1; then
    fail "blocked Bob still resumed on node B"
fi
if "$CLI" "$NODE_A_URL" --state "$RUN/bob-a1.state" whoami > /dev/null 2>&1; then
    fail "blocked Bob still resumed on node A"
fi
printf '%s\n' "ok: hub block while B was down keeps the person out on B and A"

"$CLI" "$NODE_A_URL" --state "$RUN/localadmin.state" raw "{\"n\":2,\"op\":{\"t\":\"BlockPerson\",\"user\":\"$localuser_id\",\"blocked\":true}}" > "$RUN/block-local.json"
grep -q 'Done' "$RUN/block-local.json" || fail "node-local block request failed"
if "$CLI" "$NODE_A_URL" --state "$RUN/localuser.state" whoami > /dev/null 2>&1; then
    fail "locally blocked user still active"
fi
stop_pid "$hub"
hub=$(start_hub)
PIDS="$PIDS $hub"
wait_for "$RUN/hub.log" "listening on" 10 || fail "hub restart for local block"
wait_online 25 || fail "nodes did not reconnect after hub restart"
sleep 1
if "$CLI" "$NODE_A_URL" --state "$RUN/localuser.state" whoami > /dev/null 2>&1; then
    fail "node-local block was cleared by hub restart"
fi
printf '%s\n' "ok: node-local block survives a hub restart"

cp -a "$RUN/localadmin.state" "$RUN/localadmin-watch.state"
"$CLI" "$NODE_A_URL" --state "$RUN/localadmin-watch.state" watch > "$RUN/watch.log" 2>&1 &
watch_pid=$!
PIDS="$PIDS $watch_pid"
sleep 2
kill -0 "$watch_pid" 2>/dev/null || fail "idle watch did not start"
stop_pid "$hub"
printf '%s\n' "hub stopped for 120 s"
sleep 120
"$CLI" "$NODE_A_URL" --state "$RUN/localadmin.state" whoami > /dev/null || fail "node did not serve while hub was down"
kill -0 "$watch_pid" 2>/dev/null || fail "idle connection dropped during hub outage"
hub=$(start_hub)
PIDS="$PIDS $hub"
wait_for "$RUN/hub.log" "listening on" 10 || fail "hub restart after two minute outage"
wait_online 90 || fail "nodes did not reconnect after two minute outage"
printf '%s\n' "ok: hub down for 120 s and back, nodes online again"
sleep 180
kill -0 "$watch_pid" 2>/dev/null || fail "idle joined connection did not survive five minutes"
"$CLI" "$NODE_A_URL" --state "$RUN/localadmin.state" whoami > /dev/null || fail "node not serving after five minutes"
printf '%s\n' "ok: idle joined connection survived 300 s"
printf '%s\n' "fleet-run: all scenarios passed"
