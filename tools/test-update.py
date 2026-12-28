import argparse
import hashlib
import json
import os
import platform
import queue
import signal
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path


WINDOWS = os.name == "nt"
API = "/repos/prcastro/hearth/releases"
ADDRESS = "ws://127.0.0.1:9/gateway"


class Releases(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.headers.get("Authorization"):
            self.send_error(403)
            return
        if self.path == API + "/latest":
            data = self.server.metadata
            self.server.metadata = b'{"tag_name":"v0.0.1","draft":false,"prerelease":false,"assets":[]}'
        elif self.path == API + "/assets/42" and self.headers["Accept"] == "application/octet-stream":
            self.send_response(302)
            self.send_header("Location", f"http://127.0.0.1:{self.server.server_port}/download")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        elif self.path == "/download":
            data = self.server.payload
            if self.server.manual:
                time.sleep(2)
            if self.server.corrupt:
                data = data[:-1] + b"!"
                self.server.corrupt = False
        else:
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)
        self.server.events.put(self.path)


def click_update(pid):
    if WINDOWS:
        import ctypes
        from ctypes import wintypes
        user = ctypes.windll.user32
        user.SetProcessDPIAware()
        hwnd = int(subprocess.check_output([
            "powershell", "-NoProfile", "-Command", f"(Get-Process -Id {pid}).MainWindowHandle"
        ]))
        rect = wintypes.RECT()
        if not hwnd or not user.GetClientRect(hwnd, ctypes.byref(rect)):
            raise RuntimeError("Hearth window not found")
        scale = user.GetDpiForWindow(hwnd) / 96
        point = ((rect.bottom - round(27 * scale)) << 16) | round(30 * scale)
        for msg, buttons in [(0x200, 0), (0x201, 1), (0x202, 0)]:
            user.PostMessageW(hwnd, msg, buttons, point)
    else:
        subprocess.run(["xdotool", "search", "--onlyvisible", "--name", "^Hearth$",
                        "mousemove", "--window", "%1", "30", "693", "click", "1"], check=True)


def stop_replacement(exe):
    if WINDOWS:
        subprocess.run(["powershell", "-NoProfile", "-Command",
                        "Get-Process hearth-fixture -ErrorAction SilentlyContinue | "
                        "Where-Object Path -eq $env:FIXTURE_PATH | Stop-Process -Force -PassThru | Wait-Process"],
                       env=dict(os.environ, FIXTURE_PATH=str(exe)))
    else:
        for link in Path("/proc").glob("[0-9]*/exe"):
            try:
                if link.readlink() == exe:
                    os.kill(int(link.parent.name), signal.SIGTERM)
            except (FileNotFoundError, PermissionError, ProcessLookupError):
                pass


def run(server, directory, fixture, manual):
    original = fixture.read_bytes()
    if b"HEARTH_FIXTURE_PORT" not in original:
        raise ValueError("expected a --test-update build")
    exe = directory / ("hearth-fixture.exe" if WINDOWS else "hearth-fixture")
    exe.write_bytes(original)
    exe.chmod(0o755)
    server.payload = original + b"Hearth fixture v0.0.2"
    server.manual = manual
    server.corrupt = not manual
    server.events = queue.Queue()
    arch = "arm64" if platform.machine().lower() in ("aarch64", "arm64") else "x86_64"
    name = "hearth-windows-x86_64.exe" if WINDOWS else f"hearth-linux-{arch}"
    server.metadata = json.dumps({
        "tag_name": "v0.0.2", "draft": False, "prerelease": False,
        "assets": [{"name": name, "state": "uploaded", "id": 42, "size": len(server.payload),
                    "digest": "sha256:" + hashlib.sha256(server.payload).hexdigest()}],
    }).encode()
    env = dict(os.environ, HEARTH_FIXTURE_PORT=str(server.server_port),
               LOCALAPPDATA=str(directory), XDG_DATA_HOME=str(directory), XDG_CONFIG_HOME=str(directory),
               TMPDIR=str(directory), TEMP=str(directory))
    if not manual:
        env.pop("WAYLAND_DISPLAY", None)
    app = subprocess.Popen([exe, ADDRESS], env=env, cwd=directory)

    def expect(path, click=False):
        clicked = False
        for _ in range(180 if manual else 45):
            try:
                actual = server.events.get(timeout=1)
            except queue.Empty:
                if click and not manual:
                    if exe.read_bytes() != original or app.poll() is not None:
                        raise RuntimeError("Hearth changed before receiving a valid download")
                    click_update(app.pid)
                    clicked = True
                continue
            if actual != path:
                raise RuntimeError(f"expected {path}, got {actual}")
            if click and not manual and not clicked:
                raise RuntimeError("download started without a click")
            return
        raise TimeoutError(f"waiting for {path}, original process status: {app.poll()}")

    try:
        expect(API + "/latest")
        if manual:
            print("Click the down arrow at the bottom of the community bar.", flush=True)
        else:
            expect("/download", click=True)
        expect("/download", click=True)
        expect(API + "/latest")
        if app.wait(timeout=10) != 0 or exe.read_bytes() != server.payload:
            raise RuntimeError("Hearth did not install the verified file and restart cleanly")
        if WINDOWS and Path(str(exe) + ".old").read_bytes() != original:
            raise RuntimeError("incorrect Windows backup")
        print("Passed: Hearth installed the verified update and reopened.")
        if manual and sys.stdin.isatty():
            input("Press Enter to close the test copy. ")
    finally:
        if app.poll() is None:
            app.kill()
            app.wait()
        stop_replacement(exe)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("fixture", type=Path)
    parser.add_argument("--manual", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="Hearth test ") as tmp, HTTPServer(("127.0.0.1", 0), Releases) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            run(server, Path(tmp).resolve(), args.fixture, args.manual)
        finally:
            server.shutdown()
