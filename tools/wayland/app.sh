#!/usr/bin/env bash
set -euo pipefail
export LD_LIBRARY_PATH=/out/bin PATH="/out/bin:$PATH"
url=ws://127.0.0.1:18080/gateway

hearthd --listen 127.0.0.1:18080 --media-port 18081 --public-host 127.0.0.1 --name Hearth \
    --data-dir /tmp/server >/tmp/server.out 2>/out/server.err &
for ((i = 0; i < 100; i++)); do
    if grep -q '^admin invite: .' /tmp/server.out; then break; fi
    sleep 0.1
done
cli() {
    local who=$1
    shift
    XDG_DATA_HOME="/tmp/$who" hearth-cli "$url" "$@"
}
field() {
    python3 -c 'import json, sys; print(json.load(sys.stdin)[sys.argv[1]])' "$1"
}
printf 'password123\n' >/tmp/password
cli ann --password-file /tmp/password register ann "$(sed -n 's/^admin invite: //p' /tmp/server.out)" --device Desktop >/dev/null
club=$(cli ann create-community Club | field id)
cli ann create-channel "$club" Lounge --kind voice >/dev/null
cli ben --password-file /tmp/password register ben "$(cli ann invite "$club" | field code)" --device Desktop >/dev/null

swaymsg -q 'output HEADLESS-1 resolution 1100x720 position 0 0'
swaymsg -q create_output
swaymsg -q 'output HEADLESS-2 resolution 1100x720 position 2000 0'
swaymsg -q create_output
swaymsg -q 'output HEADLESS-3 resolution 1280x720 position 4000 0'
echo 'echo HEADLESS-3' >/tmp/choice

launch() {
    swaymsg -q "focus output $1"
    shift
    "$@" &
    sleep 3
}
start_hearth() {
    XDG_DATA_HOME="/tmp/$1" XDG_CONFIG_HOME="/tmp/$1/config" HEARTH_VOICE_BACKEND=File \
        HEARTH_VOICE_CAPTURE=/dev/zero HEARTH_VOICE_PLAYBACK=/dev/null hearth "$url" >"/out/$1.log" 2>&1
}
mkfifo /tmp/mouse
python3 /proof/mouse.py 5280 720 </tmp/mouse &
exec 7>/tmp/mouse
click() {
    echo "$1 $2" >&7
    sleep 1.2
}
launch HEADLESS-3 mpv --no-config --really-quiet --no-audio --vo=wlshm --fs av://lavfi:testsrc2=s=1280x720:r=30
launch HEADLESS-1 start_hearth ann
launch HEADLESS-2 start_hearth ben
for left in 0 2000; do
    click $((left + 110)) 208
    click $((left + 794)) 24
    click $((left + 1007)) 94
done
click 724 95
grim -o HEADLESS-1 /out/picker.png
click 550 372
click 696 444
sleep 4
grim -o HEADLESS-1 /out/ann.png
grim -o HEADLESS-2 /out/ben.png
sleep 1
grim -o HEADLESS-2 /out/ben-later.png
click 1030 18
sleep 1
grim -o HEADLESS-2 /out/ben-stopped.png
grep -q 'session closed' /out/portal-wlr.log || { echo 'FAIL stopping left the portal session open'; exit 1; }
python3 /proof/check-app.py
