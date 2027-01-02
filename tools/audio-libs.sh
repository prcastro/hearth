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
        if [[ $(uname -m) == x86_64 ]]; then
            flags+=(-march=x86-64-v2)
            vpx_target=x86_64-linux-gcc
            vpx_cpu=(--disable-x86-asm)
        else
            vpx_target=arm64-linux-gcc
            vpx_cpu=(--disable-neon-asm)
        fi
        vpx_strip=strip
        ;;
    windows)
        sdk=$(cd "${LLVM_MINGW:?set LLVM_MINGW to an unpacked llvm-mingw release}" && pwd)
        cc="$sdk/bin/x86_64-w64-mingw32-clang"
        ar="$sdk/bin/llvm-ar"
        flags=(-march=x86-64-v2)
        cmake_args=(-DCMAKE_SYSTEM_NAME=Windows -DCMAKE_SYSTEM_PROCESSOR=x86_64
            -DCMAKE_AR="$ar" -DCMAKE_RANLIB="$sdk/bin/llvm-ranlib")
        vpx_target=x86_64-win64-gcc
        vpx_cpu=(--disable-x86-asm)
        vpx_strip=true
        ;;
    *) echo "usage: tools/audio-libs.sh [linux|windows]" >&2; exit 2 ;;
esac

native="$root/pkg/call/native"
out="$native/$target"
cache="$root/.hearth/audio-libs/downloads"
mkdir -p "$cache" "$out" "$native/include/vpx"
exec 9>"$native/build.lock"
flock 9
stamp=$(sha256sum "$root/tools/audio-libs.sh"; "$cc" --version)
if [[ -s "$out/libhearth_opus.a" && -s "$out/libhearth_mp3.a" && -s "$out/libhearth_rnnoise.a" && -s "$out/libhearth_vpx.a" &&
      -f "$out/stamp" &&
      -s "$native/include/dr_mp3.h" && -s "$native/include/opus.h" && -s "$native/include/opus_defines.h" &&
      -s "$native/include/opus_types.h" && -s "$native/include/rnnoise.h" &&
      -s "$native/include/vpx/vpx_encoder.h" && -s "$native/include/vpx/vpx_decoder.h" &&
      -s "$native/include/vpx/vp8cx.h" && -s "$native/include/vpx/vp8dx.h" &&
      -s "$native/include/pipewire/pipewire.h" && -s "$native/include/spa/pod/builder.h" &&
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
vpx=1.17.0
pipewire=1.0.5
dr_mp3=48837c8902700d847f791c08c3c865006380dba9
download "opus-$opus.tar.gz" "https://downloads.xiph.org/releases/opus/opus-$opus.tar.gz" \
    6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1
download "rnnoise-${rnnoise:0:8}.tar.gz" "https://codeload.github.com/xiph/rnnoise/tar.gz/$rnnoise" \
    f61ee0b3f4c4cd337303e003d333357c5eaf25ef5d75a742109ee59e9a0a3932
download "rnnoise_data-${model:0:8}.tar.gz" "https://media.xiph.org/rnnoise/models/rnnoise_data-$model.tar.gz" "$model"
download "libvpx-v$vpx.tar.gz" "https://codeload.github.com/webmproject/libvpx/tar.gz/refs/tags/v$vpx" \
    1020f184046187baa2985dbde38e0691f49c44088bca7a1842b0236c6081dc0a
download "pipewire-$pipewire.tar.gz" "https://codeload.github.com/PipeWire/pipewire/tar.gz/refs/tags/$pipewire" \
    c5a5de26d684a1a84060ad7b6131654fb2835e03fccad85059be92f8e3ffe993
download "dr_mp3-${dr_mp3:0:8}.h" "https://raw.githubusercontent.com/mackron/dr_libs/$dr_mp3/dr_mp3.h" \
    ad4d9274f7a49438950924b9592140028f76d3bcddd72ec1625349d78549f963

cd "$work"
tar xzf "$cache/opus-$opus.tar.gz"
tar xzf "$cache/rnnoise-${rnnoise:0:8}.tar.gz"
tar xzf "$cache/rnnoise_data-${model:0:8}.tar.gz" -C "rnnoise-$rnnoise" src/rnnoise_data_little.{c,h}
mv "rnnoise-$rnnoise/src/rnnoise_data_little.h" "rnnoise-$rnnoise/src/rnnoise_data.h"
tar xzf "$cache/libvpx-v$vpx.tar.gz"
tar xzf "$cache/pipewire-$pipewire.tar.gz"

echo "Building Opus $opus, RNNoise, libvpx $vpx and dr_mp3 for $target"
cmake -S "opus-$opus" -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER="$cc" \
    -DBUILD_SHARED_LIBS=OFF -DOPUS_DEEP_PLC=OFF -DOPUS_DRED=OFF -DOPUS_OSCE=OFF \
    "${cmake_args[@]}" > configure.log || { cat configure.log; exit 1; }
cmake --build build --parallel 4 --target opus > build.log || { cat build.log; exit 1; }
cp "$cache/dr_mp3-${dr_mp3:0:8}.h" dr_mp3.h
"$cc" -O3 "${flags[@]}" -DDR_MP3_IMPLEMENTATION -DDR_MP3_NO_STDIO -x c -c dr_mp3.h -o dr_mp3.o
"$ar" rcs libhearth_mp3.a dr_mp3.o
cp dr_mp3.h "$native/include/"
mv libhearth_mp3.a "$out/"
cd "rnnoise-$rnnoise"
"$cc" -O3 "${flags[@]}" -DDISABLE_DEBUG_FLOAT -Iinclude -Isrc -c \
    src/{denoise,rnn,pitch,kiss_fft,celt_lpc,nnet,nnet_default,parse_lpcnet_weights,rnnoise_data_little,rnnoise_tables}.c
"$ar" rcs libhearth_rnnoise.a ./*.o
cp ../opus-"$opus"/include/opus*.h include/rnnoise.h "$native/include/"
mv ../build/libopus.a "$out/libhearth_opus.a"
mv libhearth_rnnoise.a "$out/"

if [[ $vpx_target == x86_64-* ]]; then
    sed -i 's/emms_mmx\.asm/emms_mmx.c/' "$work/libvpx-$vpx/vpx_ports/vpx_ports.mk"
fi
mkdir -p "$work/vpx-build"
(
    cd "$work/vpx-build"
    env CC="$cc" CXX="$cc" AR="$ar" LD="$cc" AS=true STRIP="$vpx_strip" CFLAGS="${flags[*]}" \
        "../libvpx-$vpx/configure" --target="$vpx_target" --enable-pic --enable-vp8 --disable-vp9 \
        --disable-examples --disable-tools --disable-docs --disable-unit-tests \
        --disable-decode-perf-tests --disable-encode-perf-tests \
        --disable-install-docs --disable-install-bins --disable-install-srcs \
        --disable-shared --enable-static --disable-multithread \
        --disable-postproc --disable-vp9-postproc --disable-webm-io --disable-libyuv \
        "${vpx_cpu[@]}" > configure.log || { cat configure.log; exit 1; }
    make -j4 libvpx.a > build.log 2>&1 || { tail -120 build.log; exit 1; }
)
cp "$work/libvpx-$vpx"/vpx/*.h "$native/include/vpx/"
mkdir -p "$native/include/pipewire"
cp -R "$work/pipewire-$pipewire/spa/include/spa" "$native/include/"
cp "$work/pipewire-$pipewire"/src/pipewire/*.h "$native/include/pipewire/"
sed -e 's/@PIPEWIRE_API_VERSION@/"0.3"/' -e "s/@PIPEWIRE_VERSION_MAJOR@/${pipewire%%.*}/" \
    -e "s/@PIPEWIRE_VERSION_MINOR@/$(cut -d. -f2 <<<"$pipewire")/" -e "s/@PIPEWIRE_VERSION_MICRO@/${pipewire##*.}/" \
    "$work/pipewire-$pipewire/src/pipewire/version.h.in" > "$native/include/pipewire/version.h"
mv "$work/vpx-build/libvpx.a" "$out/libhearth_vpx.a"
echo "$stamp" > "$out/stamp"
