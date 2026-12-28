#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${HEARTH_BIN:-$ROOT/bin}
PORT=${HEARTH_PROOF_PORT:-18331}
MEDIA=${HEARTH_VOICE_PORT:-19331}
DISPLAY_A=${HEARTH_PROOF_DISPLAY_A:-471}
DISPLAY_B=${HEARTH_PROOF_DISPLAY_B:-472}
OUT=${HEARTH_VOICE_PROOF_DIR:-/tmp/opencode/hearth-voice-proof}
unset HEARTH_BIN HEARTH_VOICE_PORT HEARTH_PROOF_PORT HEARTH_PROOF_DISPLAY_A HEARTH_PROOF_DISPLAY_B HEARTH_VOICE_PROOF_DIR
PROXY_PORT=$((MEDIA + 1))
URL="ws://127.0.0.1:${PORT}/gateway"

for exe in hearthd hearth hearth-cli; do
  if [ ! -x "$BIN/$exe" ]; then
    export PATH="$HOME/.blood/toolchains/v0.0.25:$PATH"
    export BLOOD_CC="$ROOT/tools/cc"
    case "$exe" in
      hearthd) (cd "$ROOT" && timeout 300 blood build hearthd.main --release -o "$BIN/hearthd" >/dev/null) ;;
      hearth)
        "$ROOT/tools/audio-libs.sh" linux
        (cd "$ROOT" && timeout 300 blood build hearth.main --release -o "$BIN/hearth" >/dev/null) ;;
      hearth-cli) (cd "$ROOT" && timeout 300 blood build hearth_cli.main --release -o "$BIN/hearth-cli" >/dev/null) ;;
    esac
  fi
done

rm -rf "$OUT/server" "$OUT/ann" "$OUT/ben" "$OUT/live"
mkdir -p "$OUT/server" "$OUT/ann" "$OUT/ben" "$OUT/live"
rm -f "$OUT/ann_out.raw" "$OUT/ben_out.raw" "$OUT/proxy.log" "$OUT/window-ann.log" "$OUT/window-ben.log" "$OUT/server.out"

cat > "$OUT/udp_proxy.py" <<'PY'
import selectors, socket, struct, random, time, sys, heapq, signal, json

listen_ip, proxy_port, server_port, duration, log_path = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), float(sys.argv[4]), sys.argv[5]
listen_ip = sys.argv[1]
listen = (listen_ip, proxy_port)
SERVER = ('127.0.0.1', server_port)
LOSS = 0.05
MAX_DELAY = 0.080
ROTATE_AT = [2.5, 5.5]
ALT_IPS = ['127.0.0.3', '127.0.0.4', '127.0.0.5']

random.seed(7)
sel = selectors.DefaultSelector()
listener = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
listener.bind(listen)
listener.setblocking(False)
sel.register(listener, selectors.EVENT_READ, ('listen', None))

states = {}
scheduled = []
seq_counter = 0
start = time.monotonic()
rot_idx = 0
rotation_start = None
stats = {
    'client_to_server': 0, 'server_to_client': 0,
    'dropped_c2s': 0, 'dropped_s2c': 0,
    'challenges_s2c': 0, 'answers_c2s': 0,
    'audio_c2s': 0, 'audio_s2c': 0,
    'keepalive_c2s': 0, 'keepalive_s2c': 0,
    'reordered_c2s': 0, 'reordered_s2c': 0,
    'rotations': 0,
}
last_seq = {'c2s': {}, 's2c': {}}
logf = open(log_path, 'w')

def log(event, **kw):
    rec = {'t': round(time.monotonic() - start, 3), 'event': event, **kw}
    logf.write(json.dumps(rec) + '\n')
    logf.flush()

class State:
    def __init__(self, ext):
        self.ext = ext
        self.socks = []
        self.active = None
        self.add_ip(ALT_IPS[rot_idx % len(ALT_IPS)])
    def add_ip(self, ip):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.bind((ip, 0))
        sock.setblocking(False)
        sel.register(sock, selectors.EVENT_READ, ('upstream', self))
        self.socks.append(sock)
        self.active = sock

def parse_header(data):
    if len(data) < 14:
        return None
    ver, stream, codec, flags = data[0], data[1], data[2], data[3]
    source, seq, ts = struct.unpack('!IHI', data[4:14])
    return {'version': ver, 'stream': stream, 'codec': codec, 'flags': flags, 'source': source, 'seq': seq, 'ts': ts}

def schedule(kind, state, sock, data, direction, due):
    global seq_counter
    seq_counter += 1
    heapq.heappush(scheduled, (due, seq_counter, kind, state, sock, data, direction))

def note_order(direction, hdr):
    if hdr is None or hdr['stream'] != 0:
        return
    key = ('max', hdr['source'])
    mx = last_seq[direction].get(key)
    seq = hdr['seq']
    if mx is not None:
        delta = (mx - seq) & 0xffff
        if 0 < delta < 0x1000:
            stats['reordered_' + direction] += 1
    if mx is None or ((seq - mx) & 0xffff) < 0x8000:
        last_seq[direction][key] = seq

stop = False
def on_signal(signum, frame):
    global stop
    stop = True
signal.signal(signal.SIGTERM, on_signal)
signal.signal(signal.SIGINT, on_signal)

log('proxy_start', listen=listen, server=SERVER, loss=LOSS, max_delay_ms=MAX_DELAY*1000, rotate_at=ROTATE_AT)

while not stop:
    now = time.monotonic()
    if now - start > duration:
        break
    if rotation_start is not None and rot_idx < len(ROTATE_AT) and now >= rotation_start + ROTATE_AT[rot_idx]:
        ip = ALT_IPS[(rot_idx + 1) % len(ALT_IPS)]
        for st in states.values():
            st.add_ip(ip)
        rot_idx += 1
        stats['rotations'] += 1
        log('address_change', ip=ip, clients=len(states), upstream=[f"{ip}:{st.active.getsockname()[1]}" for st in states.values()])
    while scheduled and scheduled[0][0] <= now:
        due, _, kind, st, sock, data, direction = heapq.heappop(scheduled)
        hdr = parse_header(data)
        if direction == 's2c':
            try:
                listener.sendto(data, st.ext)
            except OSError:
                pass
            stats['server_to_client'] += 1
            note_order('s2c', hdr)
        else:
            try:
                sock.sendto(data, SERVER)
            except OSError:
                pass
            stats['client_to_server'] += 1
            note_order('c2s', hdr)
    timeout = 0.005
    if scheduled:
        timeout = min(timeout, max(0.0, scheduled[0][0] - time.monotonic()))
    for key, mask in sel.select(timeout):
        kind, st = key.data
        sock = key.fileobj
        try:
            data, addr = sock.recvfrom(65535)
        except OSError:
            continue
        now2 = time.monotonic()
        delay = random.uniform(0.0, MAX_DELAY)
        if kind == 'listen':
            if addr not in states:
                states[addr] = State(addr)
                if rotation_start is None:
                    rotation_start = now2
                active = states[addr].active.getsockname()
                log('client_new', client=str(addr), upstream=f"{active[0]}:{active[1]}")
            st = states[addr]
            hdr = parse_header(data)
            if hdr and hdr['stream'] == 4 and (hdr['flags'] & 4):
                stats['answers_c2s'] += 1
                log('challenge_answer_c2s', source=hdr['source'], client=str(addr))
            elif hdr and hdr['stream'] == 4 and (hdr['flags'] & 1):
                stats['keepalive_c2s'] += 1
            elif hdr and hdr['stream'] == 0:
                assert hdr['codec'] == 2, hdr
                stats['audio_c2s'] += 1
            if random.random() < LOSS:
                stats['dropped_c2s'] += 1
                continue
            schedule('c2s', st, st.active, data, 'c2s', now2 + delay)
        elif kind == 'upstream':
            hdr = parse_header(data)
            if hdr and hdr['stream'] == 4 and (hdr['flags'] & 2):
                stats['challenges_s2c'] += 1
                log('challenge_s2c', source=hdr['source'], to=str(sock.getsockname()), flags=hdr['flags'])
            elif hdr and hdr['stream'] == 4 and (hdr['flags'] & 1):
                stats['keepalive_s2c'] += 1
            elif hdr and hdr['stream'] == 0:
                assert hdr['codec'] == 2, hdr
                stats['audio_s2c'] += 1
            if random.random() < LOSS:
                stats['dropped_s2c'] += 1
                continue
            schedule('s2c', st, listener, data, 's2c', now2 + delay)

for entry in list(sel.get_map().values()):
    try:
        entry.fileobj.close()
    except Exception:
        pass
log('proxy_summary', **stats)
print(json.dumps(stats))
PY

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
  kill -0 "$SPID" || break
  sleep 0.1
done
INV=$(sed -n 's/^admin invite: //p' "$OUT/server.out")
if [ -z "$INV" ]; then
  echo "hearthd printed no admin invite" >&2
  exit 1
fi
printf 'password123\n' > "$OUT/pw"
XDG_DATA_HOME="$OUT/ann" "$BIN/hearth-cli" "$URL" --password-file "$OUT/pw" register ann "$INV" --device Desktop > "$OUT/ann-reg.out"
COMM=$(XDG_DATA_HOME="$OUT/ann" "$BIN/hearth-cli" "$URL" create-community Club | python3 -c 'import json,sys; print(json.load(sys.stdin)["id"])')
XDG_DATA_HOME="$OUT/ann" "$BIN/hearth-cli" "$URL" create-channel "$COMM" Lounge --kind voice > "$OUT/channel.out"
BINV=$(XDG_DATA_HOME="$OUT/ann" "$BIN/hearth-cli" "$URL" invite "$COMM" | python3 -c 'import json,sys; print(json.load(sys.stdin)["code"])')
XDG_DATA_HOME="$OUT/ben" "$BIN/hearth-cli" "$URL" --password-file "$OUT/pw" register ben "$BINV" --device Desktop > "$OUT/ben-reg.out"

python3 - "$OUT" <<'PY'
import struct, math, sys
out = sys.argv[1]
for name, freq in [('ann_in.raw', 440), ('ben_in.raw', 880)]:
    with open(out + '/' + name, 'wb') as f:
        for i in range(48000 * 11):
            f.write(struct.pack('<h', int(8000 * math.sin(2 * math.pi * freq * i / 48000.0))))
PY

Xvfb ":$DISPLAY_A" -screen 0 1100x720x24 >/dev/null 2>&1 & XVFB1=$!
Xvfb ":$DISPLAY_B" -screen 0 1100x720x24 >/dev/null 2>&1 & XVFB2=$!
sleep 1
DISPLAY=":$DISPLAY_A" XDG_DATA_HOME="$OUT/ann" XDG_CONFIG_HOME="$OUT/ann/config" HEARTH_VOICE_BACKEND=File HEARTH_VOICE_CAPTURE="$OUT/ann_in.raw" HEARTH_VOICE_PLAYBACK="$OUT/ann_out.raw" HEARTH_VOICE_STATS=1 "$BIN/hearth" "$URL" >"$OUT/window-ann.log" 2>&1 & GA=$!
DISPLAY=":$DISPLAY_B" XDG_DATA_HOME="$OUT/ben" XDG_CONFIG_HOME="$OUT/ben/config" HEARTH_VOICE_BACKEND=File HEARTH_VOICE_CAPTURE="$OUT/ben_in.raw" HEARTH_VOICE_PLAYBACK="$OUT/ben_out.raw" HEARTH_VOICE_STATS=1 "$BIN/hearth" "$URL" >"$OUT/window-ben.log" 2>&1 & GB=$!
sleep 3
python3 "$OUT/udp_proxy.py" 127.0.0.2 "$PROXY_PORT" "$MEDIA" 30 "$OUT/proxy.log" >"$OUT/proxy.out" 2>"$OUT/proxy.err" &
PROXY_PID=$!
sleep 0.2
WA=$(DISPLAY=":$DISPLAY_A" xdotool search --name Hearth | head -1)
WB=$(DISPLAY=":$DISPLAY_B" xdotool search --name Hearth | head -1)
DISPLAY=":$DISPLAY_A" xdotool windowfocus "$WA"; sleep 0.2
DISPLAY=":$DISPLAY_A" xdotool mousemove 110 159 click 1; sleep 0.8
DISPLAY=":$DISPLAY_A" xdotool mousemove 1007 94 click 1
DISPLAY=":$DISPLAY_B" xdotool windowfocus "$WB"; sleep 0.2
DISPLAY=":$DISPLAY_B" xdotool mousemove 110 159 click 1; sleep 0.8
DISPLAY=":$DISPLAY_B" xdotool mousemove 1007 94 click 1
sleep 1.6
DISPLAY=":$DISPLAY_A" import -window "$WA" "$OUT/live/01-ann-before-move.png"
DISPLAY=":$DISPLAY_B" import -window "$WB" "$OUT/live/01-ben-before-move.png"
sleep 2.8
DISPLAY=":$DISPLAY_A" import -window "$WA" "$OUT/live/02-ann-after-move1.png"
DISPLAY=":$DISPLAY_B" import -window "$WB" "$OUT/live/02-ben-after-move1.png"
sleep 3.0
DISPLAY=":$DISPLAY_A" import -window "$WA" "$OUT/live/03-ann-after-move2.png"
DISPLAY=":$DISPLAY_B" import -window "$WB" "$OUT/live/03-ben-after-move2.png"
sleep 1.0
kill "$GA" "$GB" 2>/dev/null || true
wait "$GA" 2>/dev/null || true; wait "$GB" 2>/dev/null || true
GA=""; GB=""
kill "$PROXY_PID" 2>/dev/null || true
wait "$PROXY_PID" 2>/dev/null || true
PROXY_PID=""
cat "$OUT/proxy.out"

python3 - "$OUT" <<'PY'
import json, struct, math, sys
P = sys.argv[1]
summary = json.load(open(P + '/proxy.out'))
lines = [json.loads(l) for l in open(P + '/proxy.log') if l.strip()]
events = {}
for line in lines:
    events.setdefault(line['event'], []).append(line)
print('proxy_summary', summary)
print('events', {k: len(v) for k, v in events.items()})
print('address_changes', [(e['t'], e['ip']) for e in events.get('address_change', [])])
print('challenges', len(events.get('challenge_s2c', [])))

def read_pcm(path):
    data = open(path, 'rb').read()
    n = len(data) // 2
    return struct.unpack('<%dh' % n, data[:n * 2])

def tone_amplitude(samples, freq, rate=48000):
    coeff = 2 * math.cos(2 * math.pi * freq / rate)
    s1 = s2 = 0.0
    for x in samples:
        s = s1
        s1 = x + coeff * s1 - s2
        s2 = s
    power = s1 * s1 + s2 * s2 - coeff * s1 * s2
    return math.sqrt(abs(power)) * 2.0 / len(samples)

def tone_windows(samples, freq):
    size = 2400
    return [tone_amplitude(samples[i:i + size], freq) for i in range(0, len(samples) - size + 1, size)]

for who, other in [('ann', 880), ('ben', 440)]:
    samples = read_pcm(P + '/' + who + '_out.raw')
    total = len(samples) / 48000.0
    print(who, 'output_seconds', round(total, 2), 'len_samples', len(samples))
    windows = tone_windows(samples, other)
    tail = windows[-24:-4]
    hits = sum(amp > 1500 for amp in windows)
    tail_hits = sum(amp > 1500 for amp in tail)
    print(who, '50ms tone windows', hits, '/', len(windows), 'tail', tail_hits, '/', len(tail))
    if total < 8 or hits < len(windows) / 2 or tail_hits < 12 or sum(tail) < 1500 * len(tail):
        sys.exit(f'{who} did not hear {other} Hz after address changes')

assert summary['audio_c2s'] > 200, summary
assert summary['audio_s2c'] > 400, summary
assert summary['dropped_c2s'] > 0 and summary['dropped_s2c'] > 0, summary
assert summary['reordered_c2s'] > 0 and summary['reordered_s2c'] > 0, summary
assert summary['rotations'] >= 2, summary
assert len(events.get('address_change', [])) >= 2
assert len(events.get('challenge_s2c', [])) >= 4
assert len(events.get('challenge_answer_c2s', [])) >= 2
print('PASS voice proxy proof')
PY
