#!/usr/bin/env bash
set -euo pipefail
export HOME=/tmp/home XDG_RUNTIME_DIR=/tmp/run XDG_CURRENT_DESKTOP=sway XDG_SESSION_TYPE=wayland
export WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 WLR_RENDERER=pixman LIBGL_ALWAYS_SOFTWARE=1
mkdir -p "$HOME/.config/xdg-desktop-portal-wlr" "$HOME/.config/sway" "$HOME/.config/xdg-desktop-portal"
mkdir -m 700 -p "$XDG_RUNTIME_DIR"
printf '#!/bin/sh\n. /tmp/choice\n' >/tmp/chooser
chmod +x /tmp/chooser
echo 'echo HEADLESS-1' >/tmp/choice
printf '[screencast]\nchooser_type=simple\nchooser_cmd=/tmp/chooser\n' >"$HOME/.config/xdg-desktop-portal-wlr/config"
printf '[preferred]\ndefault=wlr\n' >"$HOME/.config/xdg-desktop-portal/portals.conf"
printf 'output HEADLESS-1 resolution 1920x1080\ndefault_border none\n' >"$HOME/.config/sway/config"
if [[ -z ${DBUS_SESSION_BUS_ADDRESS:-} ]]; then exec dbus-run-session -- "$0" "$@"; fi

sway >/out/sway.log 2>&1 &
for ((i = 0; i < 100; i++)); do
    WAYLAND_DISPLAY=$(basename "$(ls "$XDG_RUNTIME_DIR"/wayland-? 2>/dev/null | head -1)")
    SWAYSOCK=$(ls "$XDG_RUNTIME_DIR"/sway-ipc.* 2>/dev/null | head -1 || true)
    [[ -n $WAYLAND_DISPLAY && -n $SWAYSOCK ]] && break
    sleep 0.1
done
export WAYLAND_DISPLAY SWAYSOCK
pipewire >/out/pipewire.log 2>&1 &
sleep 0.5
wireplumber >/out/wireplumber.log 2>&1 &
/usr/libexec/xdg-desktop-portal-wlr -l INFO >/out/portal-wlr.log 2>&1 &
sleep 0.5
/usr/libexec/xdg-desktop-portal >/out/portal.log 2>&1 &
sleep 1
"$@"
