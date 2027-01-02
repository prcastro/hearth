#!/usr/bin/env bash
set -euo pipefail

fixture=false
if [[ ${1:-} == --test-update ]]; then
    fixture=true
    shift
fi
if [ "$#" -gt 1 ] || [ "${1:-}" = "-h" ] || [ "${1:-}" = "--help" ]; then
    echo "usage: LLVM_MINGW=DIR tools/windows/package.sh [--test-update] [OUTPUT_DIR]" >&2
    exit 2
fi

root=$(cd "$(dirname "$0")/../.." && pwd)
sdk=$(cd "${LLVM_MINGW:?set LLVM_MINGW to an unpacked llvm-mingw release}" && pwd)
if $fixture; then
    out=${1:-$root/bin/update-test}
else
    out=${1:-$root/bin/windows}
fi
mkdir -p "$out"
out=$(cd "$out" && pwd)

export LLVM_MINGW="$sdk"
export BLOOD_CC="$root/tools/windows/clang"
export BLOOD_CPU="${BLOOD_CPU:-x86-64-v2}"
export INCLUDE="$root/tools/windows/include;$sdk/generic-w64-mingw32/include;$(echo "$sdk"/lib/clang/*/include)"

cd "$root"
if $fixture; then
    tools/build-gui.sh "$out/fixture.exe" --test-update --target x86_64-pc-windows-msvc
    blood build update_test.main --release --target x86_64-pc-windows-msvc -o "$out/test-update.exe"
else
    tools/build-gui.sh "$out/hearth.exe" --target x86_64-pc-windows-msvc
    blood build hearth_cli.main --release --target x86_64-pc-windows-msvc -o "$out/hearth-cli.exe"
fi

system_dlls='^(kernel32|user32|gdi32|ole32|oleaut32|imm32|dwmapi|dwrite|dcomp|dxgi|d3d12|bcrypt|ws2_32|api-ms-win-(core|crt)-.*)\.dll$'
for exe in "$out"/*.exe; do
    imports=$("$sdk/bin/llvm-readobj" --coff-imports "$exe" | sed -n 's/^  Name: //p' | tr 'A-Z' 'a-z')
    if extra=$(grep -Ev "$system_dlls" <<<"$imports"); then
        echo "$(basename "$exe") needs libraries that Windows does not include: $extra" >&2
        exit 1
    fi
done
if $fixture; then
    exit
fi

cp LICENSE assets/fonts/NotoEmoji-OFL.txt assets/fonts/GeistMono-OFL.txt assets/fonts/Doto-OFL.txt "$out/"
cp assets/emoji/LICENSE-GRAPHICS.txt "$out/Twemoji-LICENSE-GRAPHICS.txt"
cp assets/emoji/README.md "$out/Twemoji-README.md"
cp licenses/Opus-COPYING.txt licenses/RNNoise-COPYING.txt licenses/libvpx-LICENSE.txt licenses/libvpx-PATENTS.txt "$out/"
ls -l "$out"
