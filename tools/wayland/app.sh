#!/usr/bin/env bash
set -euo pipefail
. /proof-lib.sh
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
printf 'password123\n' >/tmp/password
cli ann --password-file /tmp/password register ann "$(sed -n 's/^admin invite: //p' /tmp/server.out)" --device Desktop >/dev/null
club=$(cli ann create-community Club | json_field id)
cli ann create-channel "$club" Lounge --kind voice >/dev/null
invite=$(cli ann invite "$club" | json_field code)
cli ben --password-file /tmp/password register ben "$invite" --device Desktop >/dev/null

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
proof mouse "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" 5280 720 </tmp/mouse &
exec 7>/tmp/mouse
click() {
    echo "$1 $2" >&7
    sleep 1.2
}
launch HEADLESS-3 mpv --no-config --really-quiet --no-audio --vo=wlshm --fs av://lavfi:testsrc2=s=1280x720:r=30
launch HEADLESS-1 start_hearth ann
launch HEADLESS-2 start_hearth ben
for left in 0 2000; do
    click "$left" VOICE_CHANNEL
    click "$left" MEMBERS_TOGGLE
    click "$left" JOIN_VOICE
done
click 0 SHARE_SCREEN
grim -o HEADLESS-1 /out/picker.png
click 0 WAYLAND_CHOOSE_SCREEN
click 0 WAYLAND_START_SHARING
sleep 4
grim -o HEADLESS-1 /out/ann.png
grim -o HEADLESS-2 /out/ben.png
sleep 1
grim -o HEADLESS-2 /out/ben-later.png
click 0 STOP_SHARING
sleep 1
grim -o HEADLESS-2 /out/ben-stopped.png
grep -q 'session closed' /out/portal-wlr.log || { echo 'FAIL stopping left the portal session open'; exit 1; }
proof wayland /out
