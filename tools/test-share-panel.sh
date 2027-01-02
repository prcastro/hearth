#!/usr/bin/env bash
set -euo pipefail

missing=()
for tool in Xvfb xvfb-run xauth openbox xdotool xprop xmessage import convert compare timeout; do
    command -v "$tool" >/dev/null || missing+=("$tool")
done
if ((${#missing[@]})); then
    printf 'test-share-panel: missing required programs: %s (see docs/BUILD.md)\n' "${missing[*]}" >&2
    exit 127
fi

if [[ -z ${HEARTH_PANEL_XVFB:-} ]]; then
    export HEARTH_PANEL_XVFB=1
    exec xvfb-run -a -s '-screen 0 1280x800x24' "$0" "$@"
fi

unset WAYLAND_DISPLAY
export XDG_SESSION_TYPE=x11
export HEARTH_DEMO=share-panel
program=${1:-bin/hearth-demo}
out=$(mktemp -d "${TMPDIR:-/tmp}/hearth-panel.XXXXXXXX")
echo "$out"
openbox >"$out/openbox.log" 2>&1 &
wm=$!
app=
other=
trap 'kill "$wm" ${app:+"$app"} ${other:+"$other"} 2>/dev/null || true' EXIT
timeout 5 sh -c 'until xprop -root _NET_SUPPORTING_WM_CHECK | grep -q "window id"; do sleep .1; done'

for button in stop leave quit; do
    "$program" >"$out/$button.log" 2>&1 &
    app=$!
    main=$(timeout 8 xdotool search --sync --onlyvisible --pid "$app" --name --all '^Hearth$')
    panel=$(timeout 8 xdotool search --sync --onlyvisible --pid "$app" --name --all '^Hearth sharing$')
    [[ $main != "$panel" && $(xdotool getactivewindow) == "$main" ]]
    if [[ $button == quit ]]; then
        xdotool key ctrl+q
        wait "$app"
        app=
        if xdotool search --onlyvisible --name '^Hearth sharing$'; then exit 1; fi
        echo 'Quit closed both windows'
        continue
    fi
    state=$(xprop -id "$panel" _NET_WM_STATE)
    [[ $state == *"_NET_WM_STATE_ABOVE"* && $state == *"_NET_WM_STATE_SKIP_TASKBAR"* ]]
    xdotool mousemove --window "$panel" 50 26 mousedown 1 sleep .1 mousemove_relative 350 200 sleep .2 mouseup 1
    xmessage -title "Other app" -geometry 820x480+160+100 "Window under the sharing controls" >"$out/other.log" 2>&1 &
    other=$!
    below=$(timeout 5 xdotool search --sync --onlyvisible --name '^Other app$')
    xdotool windowactivate --sync "$below" windowraise "$below" mousemove 4 4 sleep .4
    eval "$(xdotool getwindowgeometry --shell "$panel")"
    [[ $X -gt 300 && $Y -gt 150 && $(xdotool getactivewindow) == "$below" ]]
    xprop -root _NET_CLIENT_LIST_STACKING | grep -Eq "$(printf '0x%x' "$below").*$(printf '0x%x' "$panel")"
    import -window root "$out/$button.png"
    convert "$out/$button.png" -crop "${WIDTH}x${HEIGHT}+$X+$Y" +repage "$out/$button-crop.png"
    import -window "$panel" "$out/$button-panel.png"
    compare -metric AE "$out/$button-crop.png" "$out/$button-panel.png" null: 2>"$out/$button-diff.txt"
    x=142
    expected='Stopped sharing'
    if [[ $button == leave ]]; then
        x=182
        expected='Left voice'
    fi
    xdotool mousemove --window "$panel" "$x" 26 sleep .3
    import -window "$panel" "$out/$button-tip.png"
    xdotool click 1
    timeout 5 sh -c 'while xdotool search --onlyvisible --name "^Hearth sharing$" >/dev/null; do sleep .1; done'
    if xdotool search --onlyvisible --name '^Hearth sharing$'; then exit 1; fi
    grep -Fx "$expected" "$out/$button.log"
    xdotool getwindowname "$main" | grep -Fx Hearth
    kill "$other" "$app"
    wait "$other" || true
    wait "$app" || true
    other=
    app=
done
