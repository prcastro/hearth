#!/bin/sh
# usage: tools/shot.sh PROGRAM OUTPUT.png [xdotool arguments...]
set -eu
program=$1; output=$2; shift 2
display=":$((200 + $$ % 700))"
Xvfb "$display" -screen 0 1100x720x24 >/dev/null 2>&1 &
server=$!
trap 'kill "$app" "$server" 2>/dev/null || true' EXIT
sleep 1
DISPLAY=$display "$program" >/dev/null 2>&1 &
app=$!
sleep 2
if [ "$#" -gt 0 ]; then DISPLAY=$display xdotool "$@"; sleep 1; fi
DISPLAY=$display import -window root "$output"
