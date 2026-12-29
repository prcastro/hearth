import array
import math
import os
from pathlib import Path
import signal
import subprocess as sp
import sys
import time

out = Path(sys.argv[1])
displays = sys.argv[2:5]
ann, ben, cam = displays
pids = {"ann": int(sys.argv[5]), "ben": int(sys.argv[6]), "cam": int(sys.argv[7])}
playback = out / "cam.out"
windows = {}
ANNOUNCE = (836, 95)
SHARE = (656, 95)
CAMERA_CONFIRM = (690, 513)
CAMERA_COLOR = (220, 40, 140)
BEN_CAMERA_COLOR = (90, 40, 180)
AURORA_COLOR = (67, 237, 216)
SUNSET_COLOR = (227, 66, 26)


def x(display, *args):
    return sp.check_output(["xdotool", *map(str, args)], env=dict(os.environ, DISPLAY=display), timeout=10)


def click(display, x_pos, y_pos):
    x(display, "mousemove", x_pos, y_pos, "click", 1)
    time.sleep(.45)


def shot(display, name):
    path = out / f"{name}.png"
    sp.run(["import", "-display", display, "-window", windows[display], path], check=True)
    return sp.check_output(["convert", path, "-depth", "8", "rgb:-"])


def fd_count(pid):
    total = 0
    fd_dir = Path(f"/proc/{pid}/fd")
    if not fd_dir.exists():
        return 0
    for entry in fd_dir.iterdir():
        try:
            target = os.readlink(entry)
        except OSError:
            continue
        if "hearth-camera-test" in target:
            total += 1
    return total


def wait_fd(pid, expected, timeout=6):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if fd_count(pid) == expected:
            return
        time.sleep(.1)
    raise AssertionError(f"expected {expected} open camera handles, found {fd_count(pid)}")


def near(data, color, tolerance=48):
    r, g, b = color
    found = set()
    width = 1100
    for i in range(0, len(data), 3):
        if abs(data[i] - r) <= tolerance and abs(data[i + 1] - g) <= tolerance and abs(data[i + 2] - b) <= tolerance:
            found.add(i // 3)
    return found


def camera_present(display, name, color, present, tolerance=48):
    deadline = time.time() + (5 if present else 0)
    while True:
        data = shot(display, name)
        pixels = near(data, color, tolerance)
        if len(pixels) > 500 or time.time() >= deadline:
            break
        time.sleep(.3)
    print(name, color, len(pixels), flush=True)
    if present:
        assert len(pixels) > 500, (name, len(pixels))
    else:
        assert len(pixels) < 150, (name, len(pixels))
    return data, pixels


def camera_moving(display, color, label, tolerance=48):
    first = shot(display, f"{label}-a")
    first_pixels = near(first, color, tolerance)
    assert len(first_pixels) > 500, label
    time.sleep(.7)
    second = shot(display, f"{label}-b")
    changed = 0
    for pixel in first_pixels:
        i = pixel * 3
        if abs(first[i] - second[i]) + abs(first[i + 1] - second[i + 1]) + abs(first[i + 2] - second[i + 2]) > 45:
            changed += 1
    print(f"{label} changed {changed}/{len(first_pixels)}", flush=True)
    assert changed > len(first_pixels) * .03, (label, changed, len(first_pixels))


def open_camera(display, y=95):
    click(display, ANNOUNCE[0], y)
    time.sleep(.8)


def hear(start, end, frequency):
    pcm = array.array("h")
    with playback.open("rb") as file:
        file.seek(start)
        pcm.frombytes(file.read(end - start))
    coeff = 2 * math.cos(2 * math.pi * frequency / 48000)
    hits = 0
    windows_count = len(pcm) // 2400
    for pos in range(windows_count):
        a = b = 0
        for value in pcm[pos * 2400:(pos + 1) * 2400]:
            a, b = value + coeff * a - b, a
        if math.sqrt(abs(a * a + b * b - coeff * a * b)) / 1200 > 900:
            hits += 1
    print(f"cam heard {frequency} Hz in {hits}/{windows_count} 50 ms windows")
    assert hits > windows_count * .6 and windows_count > 20


def join_call(display):
    click(display, 110, 159)
    time.sleep(.5)
    click(display, 1007, 94)
    time.sleep(1.2)


def share_window(display, y=95):
    click(display, SHARE[0], y)
    time.sleep(.8)
    click(display, 465, 318)
    click(display, 700, 552)
    time.sleep(1.5)


def start_camera(display, who, y=95):
    open_camera(display, y)
    click(display, *CAMERA_CONFIRM)
    time.sleep(1.5)
    wait_fd(pids[who], 1)
    shot(display, f"{who}-camera-live")


def main():
    for display in displays:
        window = x(display, "search", "--sync", "--onlyvisible", "--name", "^Hearth$").splitlines()[0].decode()
        windows[display] = window
        x(display, "windowraise", window, "windowfocus", window)
    time.sleep(2)
    join_call(ann)
    join_call(cam)
    time.sleep(.5)
    camera_present(cam, "cam-before-preview", CAMERA_COLOR, False)
    open_camera(ann)
    wait_fd(pids["ann"], 1)
    camera_present(cam, "cam-during-preview", CAMERA_COLOR, False)
    shot(ann, "ann-camera-picker")
    x(ann, "key", "Escape")
    time.sleep(.6)
    wait_fd(pids["ann"], 0)
    start_camera(ann, "ann")
    camera_present(cam, "cam-one-camera", CAMERA_COLOR, True)
    camera_moving(cam, CAMERA_COLOR, "ann-camera")
    start = playback.stat().st_size
    time.sleep(1.8)
    hear(start, playback.stat().st_size, 440)

    share_window(ann, 131)
    camera_present(cam, "cam-camera-and-screen", CAMERA_COLOR, True)
    camera_moving(cam, CAMERA_COLOR, "ann-camera-with-screen")
    camera_present(cam, "cam-ann-screen", AURORA_COLOR, True, 40)
    camera_moving(cam, AURORA_COLOR, "ann-screen", 40)
    time.sleep(.8)

    join_call(ben)
    start_camera(ben, "ben")
    open_camera(cam)
    wait_fd(pids["cam"], 1)
    shot(cam, "cam-refused-picker")
    share_window(ben, 131)
    wait_fd(pids["ann"], 1)
    wait_fd(pids["ben"], 1)
    camera_present(cam, "cam-four-videos", CAMERA_COLOR, True)
    camera_present(cam, "cam-four-videos-ben", BEN_CAMERA_COLOR, True)
    camera_present(cam, "cam-four-videos-aurora", AURORA_COLOR, True, 40)
    camera_present(cam, "cam-four-videos-sunset", SUNSET_COLOR, True, 30)
    start = playback.stat().st_size
    time.sleep(1.8)
    hear(start, playback.stat().st_size, 440)
    hear(start, playback.stat().st_size, 880)
    click(cam, *CAMERA_CONFIRM)
    time.sleep(1.2)
    wait_fd(pids["cam"], 0)
    shot(cam, "cam-refused")
    assert fd_count(pids["ann"]) == 1 and fd_count(pids["ben"]) == 1

    click(ann, ANNOUNCE[0], 167)
    time.sleep(1.2)
    wait_fd(pids["ann"], 0)
    camera_present(cam, "cam-after-ann-off", CAMERA_COLOR, False)
    camera_present(cam, "cam-after-ann-off-ben", BEN_CAMERA_COLOR, True)
    camera_present(cam, "cam-after-ann-off-screen", AURORA_COLOR, True, 40)
    start_camera(ann, "ann", 131)
    time.sleep(.8)
    click(ann, 265, 693)
    time.sleep(1.5)
    wait_fd(pids["ann"], 0)
    camera_present(cam, "cam-after-ann-left", CAMERA_COLOR, False)
    assert fd_count(pids["ben"]) == 1

    open_camera(cam)
    wait_fd(pids["cam"], 1)
    shot(cam, "cam-preview-before-close")
    x(cam, "windowfocus", windows[cam])
    x(cam, "key", "ctrl+q")
    deadline = time.time() + 6
    while time.time() < deadline and Path(f"/proc/{pids['cam']}").exists():
        time.sleep(.1)
    assert not Path(f"/proc/{pids['cam']}").exists(), "camera client did not close"
    assert "crash" not in (out / "cam.log").read_text(errors="replace"), "camera client crashed while closing"
    print("PASS: synthetic camera preview, live, screen+camera, limit, off, leave and quit", out)


try:
    main()
finally:
    for pid in pids.values():
        try:
            os.kill(pid, signal.SIGTERM)
        except OSError:
            pass
