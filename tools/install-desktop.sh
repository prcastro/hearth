#!/bin/sh
set -eu

dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
data=${XDG_DATA_HOME:-$HOME/.local/share}

if [ ! -x "$dir/hearth" ] || [ ! -f "$dir/share/applications/hearth.desktop" ]; then
    printf '%s\n' "Run this script from the unpacked Hearth package." >&2
    exit 1
fi
case "$dir" in
    *[\"\`\$\\%\&\|]* | *"
"*)
        printf '%s\n' "Move Hearth to a folder without special characters in its path, then try again." >&2
        exit 1
        ;;
esac

mkdir -p "$data/applications" "$data/icons"
cp -R "$dir/share/icons/hicolor" "$data/icons/"
sed "s|^Exec=.*|Exec=\"$dir/hearth\"|" "$dir/share/applications/hearth.desktop" > "$data/applications/hearth.desktop"
printf '%s\n' "Hearth is in the app menu. Run this again if you move the folder."
