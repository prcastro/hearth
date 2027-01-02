#!/usr/bin/env bash
set -euo pipefail
test=/out/capture-test

while_sharing() {
    local change=$1
    shift
    "$test" "$@" >/out/sharing.log &
    sharing=$!
    for ((i = 0; i < 80; i++)); do
        if grep -q sharing /out/sharing.log; then break; fi
        sleep 0.1
    done
    bash -c "$change"
    wait "$sharing"
    cat /out/sharing.log
}

background() {
    swaymsg -q "output HEADLESS-1 bg $1 stretch"
    sleep 0.5
}
convert -size 960x540 xc:'#c02040' xc:'#20c040' +append /tmp/top.png
convert -size 960x540 xc:'#2040c0' xc:'#e0c020' +append /tmp/bottom.png
convert /tmp/top.png /tmp/bottom.png -append /tmp/corners.png
background /tmp/corners.png

"$test" corners 640 c02040 20c040 2040c0 e0c020
"$test" still
"$test" repeat

for transform in 90 180 270 flipped flipped-90 flipped-180 flipped-270; do
    swaymsg -q "output HEADLESS-1 transform $transform"
    sleep 0.5
    half_width=640
    [[ $transform == *90 || $transform == *270 ]] && half_width=202
    "$test" corners "$half_width" c02040 20c040 2040c0 e0c020
done
swaymsg -q 'output HEADLESS-1 transform normal'

mpv --no-config --really-quiet --no-audio --vo=wlshm --fs av://lavfi:testsrc2=s=1280x720:r=30 >/out/player.log 2>&1 &
player=$!
sleep 1.5
"$test" motion
kill "$player"

echo 'exit 1' >/tmp/choice
"$test" refused
echo 'exec sleep 30' >/tmp/choice
"$test" pending
pkill -x sleep || true
swaymsg -q create_output

echo 'echo HEADLESS-2' >/tmp/choice
sleep 0.5
while_sharing "swaymsg -q 'output HEADLESS-2 unplug'" revoked
echo 'echo HEADLESS-1' >/tmp/choice
pkill -x wireplumber
sleep 0.5
"$test" stalled
wireplumber >/out/wireplumber-again.log 2>&1 &
sleep 1
while_sharing "pkill -9 -f '^/usr/libexec/xdg-desktop-portal-wlr'" revoked
echo 'PASS all Wayland capture checks'
