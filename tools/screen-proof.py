import array
import math
import os
from pathlib import Path
import signal
import subprocess as sp
import sys
import time


out = Path(sys.argv[1])
ann, ben, cam = sys.argv[2:]
windows = {}
clips = []
recording = None


def x(display, *args):
    return sp.check_output(["xdotool", *map(str, args)], env=dict(os.environ, DISPLAY=display), timeout=10)


def click(display, x_pos, y_pos):
    x(display, "mousemove", x_pos, y_pos, "click", 1)
    time.sleep(.55)


def shot(display, name):
    path = out / f"{name}.png"
    sp.run(["import", "-display", display, "-window", windows[display], path], check=True)
    data = sp.check_output(["convert", path, "-crop", "736x160+328+211", "-resize", "184x40!",
                            "-depth", "8", "rgb:-"])
    teal = set()
    orange = set()
    for i in range(0, len(data), 3):
        r, g, b = data[i:i+3]
        if g > 95 and g > r + 70 and b > r + 70:
            teal.add(i)
        if r > 155 and r > g + 60 and g > b + 20:
            orange.add(i)
    print(name, len(teal), len(orange), flush=True)
    return data, teal, orange


def check_picture(display, name, aurora, sunset):
    data, teal, orange = shot(display, name)
    for pixels, visible in [(teal, aurora), (orange, sunset)]:
        assert len(pixels) > 500 if visible else len(pixels) < 180, name
    return data, teal, orange


def finish_clip():
    global recording
    if recording:
        recording.send_signal(signal.SIGINT)
        assert recording.wait(timeout=8) in (0, 255)
        recording = None


def record(display, caption):
    global recording
    finish_clip()
    name = f"clip-{len(clips)}.mp4"
    clips.append(f"file '{name}'\n")
    recording = sp.Popen([
        "ffmpeg", "-nostdin", "-loglevel", "error", "-f", "x11grab", "-framerate", "15",
        "-video_size", "1100x720", "-i", display, "-vf",
        f"pad=1100:786:0:0:0x222631,drawtext=font=DejaVuSans:fontsize=24:fontcolor=white:text='{caption}':x=30:y=741",
        "-c:v", "libx264", "-threads", "2", "-preset", "veryfast", "-pix_fmt", "yuv420p", out / name])
    time.sleep(.65)


def hear(start, end, frequency):
    pcm = array.array("h")
    with (out / "cam.out").open("rb") as file:
        file.seek(start)
        pcm.frombytes(file.read(end - start))
    coeff = 2 * math.cos(2 * math.pi * frequency / 48000)
    hits = 0
    windows = len(pcm) // 2400
    for pos in range(windows):
        a = b = 0
        for value in pcm[pos*2400:(pos+1)*2400]:
            a, b = value + coeff * a - b, a
        if math.sqrt(abs(a*a + b*b - coeff*a*b)) / 1200 > 900:
            hits += 1
    print(f"cam heard {frequency} Hz in {hits}/{windows} 50 ms windows")
    assert hits > windows * .6 and windows > 20


def choose(display, who):
    click(display, 850, 95)
    shot(display, f"{who}-picker")
    click(display, 465, 318)
    shot(display, f"{who}-selected")


def check_motion(first, samples, pixels, source):
    changed = max(sum(sum(abs(first[i+c] - frame[i+c]) for c in range(3)) > 38
                      for i in pixels) for frame in samples)
    print(f"{source} changed in {changed}/{len(pixels)} sampled pixels")
    assert changed > len(pixels) * .25, source


def prove():
    for display in [ann, ben, cam]:
        window = x(display, "search", "--sync", "--onlyvisible", "--name", "^Hearth$").splitlines()[0].decode()
        windows[display] = window
        x(display, "windowraise", window, "windowfocus", window)
    time.sleep(2)
    for display in windows:
        click(display, 110, 159)
        click(display, 1007, 94)
    time.sleep(1)
    shot(ann, "ann-call")
    record(ann, "Ann   /   Choose a window before sharing")
    choose(ann, "ann")
    check_picture(cam, "before-confirm", False, False)
    time.sleep(.5)
    click(ann, 700, 552)
    time.sleep(1.8)
    shot(ann, "ann-sharing")
    record(cam, "Cam   /   Watching Ann in the voice channel")
    check_picture(cam, "one", True, False)
    time.sleep(1)
    record(ben, "Ben   /   Share a second window while watching Ann")
    choose(ben, "ben")
    click(ben, 700, 552)
    time.sleep(1.7)
    record(cam, "Cam   /   Two live windows in the same call")
    first, teal, orange = check_picture(cam, "both", True, True)
    start = (out / "cam.out").stat().st_size
    samples = []
    for i in range(4):
        time.sleep(.52)
        frame, _, _ = check_picture(cam, f"both-{i}", True, True)
        samples.append(frame)
    end = (out / "cam.out").stat().st_size
    check_motion(first, samples, teal, "Aurora")
    check_motion(first, samples, orange, "Sunset")
    for tone in (440, 880):
        hear(start, end, tone)
    check_picture(ann, "ann-sees-ben", True, True)
    check_picture(ben, "ben-sees-ann", True, True)
    click(cam, 485, 255)
    check_picture(cam, "enlarged", True, False)
    time.sleep(.8)
    click(cam, 485, 255)
    check_picture(cam, "restored", True, True)
    time.sleep(.7)
    record(ann, "Ann   /   Stop sharing and stay in the call")
    click(ann, 1007, 18)
    time.sleep(1.2)
    check_picture(ann, "ann-stopped", False, True)
    record(cam, "Cam   /   Ben is still sharing and Ann is still speaking")
    check_picture(cam, "stopped", False, True)
    start = (out / "cam.out").stat().st_size
    time.sleep(1.8)
    hear(start, (out / "cam.out").stat().st_size, 440)
    record(ben, "Ben   /   Leave the call while sharing")
    click(ben, 265, 693)
    time.sleep(1)
    record(cam, "Cam   /   Leaving the call also ends the share")
    check_picture(cam, "left", False, False)
    time.sleep(1)


try:
    prove()
finally:
    finish_clip()
(out / "clips.txt").write_text("".join(clips))
sp.run(["ffmpeg", "-loglevel", "error", "-f", "concat", "-i", out / "clips.txt", "-c", "copy",
        "-movflags", "+faststart", out / "screens.mp4"], check=True)
print("PASS: two live screens with voice, stop and leave", out / "screens.mp4")
