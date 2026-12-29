#!/bin/sh
set -eu

dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
data=${XDG_DATA_HOME:-$HOME/.local/share}
program=${1:-$dir/hearth}

if [ ! -f "$dir/share/applications/hearth.desktop" ]; then
    printf '%s\n' "Run this script from the unpacked Hearth files." >&2
    exit 1
fi
if [ ! -f "$program" ]; then
    printf '%s\n' "Hearth is not at $program. Run: $0 PATH_TO_HEARTH" >&2
    exit 1
fi
if [ ! -x "$program" ]; then
    printf '%s\n' "Make Hearth executable first: chmod +x $program" >&2
    exit 1
fi
program=$(CDPATH= cd -- "$(dirname -- "$program")" && pwd)/$(basename -- "$program")
case "$program" in
    *[\"\`\$\\%\&\|]* | *"
"*)
        printf '%s\n' "Move Hearth to a folder without special characters in its path, then try again." >&2
        exit 1
        ;;
esac

mkdir -p "$data/applications" "$data/icons"
cp -R "$dir/share/icons/hicolor" "$data/icons/"
sed "s|^Exec=.*|Exec=\"$program\"|" "$dir/share/applications/hearth.desktop" > "$data/applications/hearth.desktop"
printf '%s\n' "Hearth is in the app menu. Run this again if you move Hearth."
