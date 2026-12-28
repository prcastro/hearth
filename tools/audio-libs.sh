#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "$0")/.." && pwd)
target=${1:-linux}
cmake_args=()
case "$target" in
    linux)
        cc=${HEARTH_CLANG:-clang-19}
        ar=ar
        cmake_args=(-DCMAKE_POSITION_INDEPENDENT_CODE=ON)
        flags=(-fPIC)
        if [[ $(uname -m) == x86_64 ]]; then flags+=(-march=x86-64-v2); fi
        ;;
    windows)
        sdk=$(cd "${LLVM_MINGW:?set LLVM_MINGW to an unpacked llvm-mingw release}" && pwd)
        cc="$sdk/bin/x86_64-w64-mingw32-clang"
        ar="$sdk/bin/llvm-ar"
        flags=(-march=x86-64-v2)
        cmake_args=(-DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64
            -DCMAKE_AR="$ar" -DCMAKE_RANLIB="$sdk/bin/llvm-ranlib")
        ;;
    *) echo "usage: tools/audio-libs.sh [linux|windows]" >&2; exit 2 ;;
esac

native="$root/pkg/call/native"
out="$native/$target"
cache="$root/.hearth/audio-libs/downloads"
mkdir -p "$cache" "$out" "$native/include"
exec 9>"$native/build.lock"
flock 9
stamp=$(sha256sum "$root/tools/audio-libs.sh"; "$cc" --version)
if [[ -s "$out/libhearth_opus.a" && -s "$out/libhearth_rnnoise.a" && -f "$out/stamp" &&
      -s "$native/include/opus.h" && -s "$native/include/opus_defines.h" &&
      -s "$native/include/opus_types.h" && -s "$native/include/rnnoise.h" &&
      $(cat "$out/stamp") == "$stamp" ]]; then
    exit 0
fi

work=$(mktemp -d "$native/build.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
download() {
    local path="$cache/$1" url=$2 hash=$3
    if [[ ! -f "$path" ]] || ! echo "$hash  $path" | sha256sum --check --status; then
        curl -fsSL --retry 3 -o "$work/$1" "$url"
        echo "$hash  $work/$1" | sha256sum --check
        mv "$work/$1" "$path"
    fi
}

opus=1.6.1
rnnoise=70f1d256acd4b34a572f999a05c87bf00b67730d
model=0a8755f8e2d834eff6a54714ecc7d75f9932e845df35f8b59bc52a7cfe6e8b37
download "opus-$opus.tar.gz" "https://downloads.xiph.org/releases/opus/opus-$opus.tar.gz" \
    6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1
download "rnnoise-${rnnoise:0:8}.tar.gz" "https://codeload.github.com/xiph/rnnoise/tar.gz/$rnnoise" \
    f61ee0b3f4c4cd337303e003d333357c5eaf25ef5d75a742109ee59e9a0a3932
download "rnnoise_data-${model:0:8}.tar.gz" "https://media.xiph.org/rnnoise/models/rnnoise_data-$model.tar.gz" "$model"

cd "$work"
tar xzf "$cache/opus-$opus.tar.gz"
tar xzf "$cache/rnnoise-${rnnoise:0:8}.tar.gz"
tar xzf "$cache/rnnoise_data-${model:0:8}.tar.gz" -C "rnnoise-$rnnoise" src/rnnoise_data_little.{c,h}
mv "rnnoise-$rnnoise/src/rnnoise_data_little.h" "rnnoise-$rnnoise/src/rnnoise_data.h"

echo "Building Opus $opus and RNNoise for $target"
cmake -S "opus-$opus" -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER="$cc" \
    -DBUILD_SHARED_LIBS=OFF -DOPUS_DEEP_PLC=OFF -DOPUS_DRED=OFF -DOPUS_OSCE=OFF \
    "${cmake_args[@]}" > configure.log || { cat configure.log; exit 1; }
cmake --build build --parallel 4 --target opus > build.log || { cat build.log; exit 1; }
cd "rnnoise-$rnnoise"
"$cc" -O3 "${flags[@]}" -DDISABLE_DEBUG_FLOAT -Iinclude -Isrc -c \
    src/{denoise,rnn,pitch,kiss_fft,celt_lpc,nnet,nnet_default,parse_lpcnet_weights,rnnoise_data_little,rnnoise_tables}.c
"$ar" rcs libhearth_rnnoise.a ./*.o
cp ../opus-"$opus"/include/opus*.h include/rnnoise.h "$native/include/"
mv ../build/libopus.a "$out/libhearth_opus.a"
mv libhearth_rnnoise.a "$out/"
echo "$stamp" > "$out/stamp"
