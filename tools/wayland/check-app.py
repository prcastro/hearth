import subprocess

BARS = [(255, 0, 0), (0, 255, 0), (255, 255, 0), (0, 0, 255), (255, 0, 255), (0, 255, 255)]
LEFT, TOP, WIDTH, HEIGHT = 325, 174, 740, 416


def picture(name):
    return subprocess.check_output(["convert", f"/out/{name}.png", "-crop", f"{WIDTH}x{HEIGHT}+{LEFT}+{TOP}",
                                    "-depth", "8", "rgb:-"])


def bars_match(pixels):
    for i, expected in enumerate(BARS):
        at = (125 * WIDTH + int((i + .5) * WIDTH / len(BARS))) * 3
        if any(abs(a - b) > 60 for a, b in zip(pixels[at:at + 3], expected)):
            return False
    return True


sharing, later, stopped = map(picture, ("ben", "ben-later", "ben-stopped"))
changed = sum(a != b for a, b in zip(sharing, later))
assert bars_match(sharing) and bars_match(later), "Ben does not see Ann's screen"
assert changed > 2000, f"Ben's picture is not moving: {changed} changed values"
assert not bars_match(stopped), "Ben still sees Ann's screen after she stopped"
print(f"PASS Ben sees Ann's Wayland screen move ({changed} changed values) and disappear when she stops")
