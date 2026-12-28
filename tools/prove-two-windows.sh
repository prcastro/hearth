#!/usr/bin/env bash
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
. "$ROOT/tools/proof-lib.sh"
OUT=$(mktemp -d "${TMPDIR:-/tmp}/hearth-two-windows.XXXXXX")
BIN="$OUT/bin"
echo "proof files: $OUT"
build_programs "$BIN" \
  hearthd hearthd.main --release \
  hearth hearth.main --release \
  hearth-cli hearth_cli.main --release
PORT=$(free_ports 1)
start_display "$OUT/display"
trap 'kill "$DISPLAY_PID" 2>/dev/null || true' EXIT
export BIN OUT PORT DISPLAY="$DISPLAY_NAME"
python3 - <<'PY'
import json, os, subprocess, time
bin_dir = os.environ["BIN"]
out = os.environ["OUT"]
port = os.environ["PORT"]
for d in ["server", "data", "shots"]:
    os.makedirs(os.path.join(out, d), exist_ok=True)
env = dict(os.environ, XDG_DATA_HOME=os.path.join(out, "data"), XDG_CONFIG_HOME=os.path.join(out, "cfg"))
procs = []
try:
    server = subprocess.Popen([os.path.join(bin_dir, "hearthd"), "--listen", f"127.0.0.1:{port}", "--media-port", "0", "--name", "Hearth", "--data-dir", os.path.join(out, "server")], stdout=open(os.path.join(out, "server.out"), "w"), stderr=subprocess.STDOUT)
    procs.append(server)
    time.sleep(1.5)
    assert server.poll() is None, f"the server stopped at startup; logs are in {out}"
    invite = [l.split(": ")[1].strip() for l in open(os.path.join(out, "server.out")) if l.startswith("admin invite")][0]
    pw = os.path.join(out, "pw")
    open(pw, "w").write("password123")
    url = f"ws://127.0.0.1:{port}/gateway"
    reg = subprocess.run([os.path.join(bin_dir, "hearth-cli"), url, "--password-file", pw, "register", "ann", invite, "--device", "Desktop"], env=env, capture_output=True, text=True, check=True)
    first = subprocess.Popen([os.path.join(bin_dir, "hearth"), url], env=env, stdout=open(os.path.join(out, "first.log"), "w"), stderr=subprocess.STDOUT)
    procs.append(first)
    manifest = os.path.join(out, "data", "hearth", "servers.json")
    for _ in range(50):
        if os.path.exists(manifest) and '"servers"' in open(manifest).read():
            break
        time.sleep(0.2)
    before = json.load(open(manifest))
    assert len(before["servers"]) == 1, before
    second = subprocess.Popen([os.path.join(bin_dir, "hearth"), url], env=env, stdout=open(os.path.join(out, "second.log"), "w"), stderr=subprocess.STDOUT)
    procs.append(second)
    time.sleep(3.5)
    after = json.load(open(manifest))
    assert len(after["servers"]) == len(before["servers"]), (before, after)
    assert after["servers"][0]["address"] == before["servers"][0]["address"], (before, after)
    windows = subprocess.check_output(["xdotool", "search", "--name", "^Hearth$"], env=env, text=True).split()
    assert len(windows) >= 2, windows
    shot = os.path.join(out, "shots", "second-window.png")
    subprocess.run(["import", "-window", windows[-1], shot], env=env, check=True)
    print("PASS two windows keep the saved list", after)
finally:
    for p in reversed(procs):
        p.terminate()
        try:
            p.wait(timeout=3)
        except Exception:
            p.kill()
PY
rm -rf "$BIN"
