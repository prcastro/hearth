# Building x86_64 Linux programs on another machine

This works from an ARM Linux machine with Blood 0.0.25, Clang 19, lld 19 and the FreeType and HarfBuzz headers in `/usr/include`. The server and command line client ran under an emulator; the window app was built this way but not run.

You need a folder holding an unpacked x86_64 system, here `$SYSROOT`:

1. Unpack the amd64 packages of Ubuntu 22.04 and their dependencies into it with `dpkg-deb -x`: `libc6-dev libgcc-11-dev libwayland-dev libxkbcommon-dev libxcb1-dev libxcb-randr0-dev libxcb-render0-dev libharfbuzz-dev libfontconfig-dev libfreetype-dev libdbus-1-dev`. Make absolute symbolic links in it relative.
2. From the `wgpu-linux-x86_64-release.zip` of wgpu-native v29.0.1.1, copy `libwgpu_native.a` to `$SYSROOT/usr/local/lib` and `include/webgpu` to `$SYSROOT/usr/include`. Leave out the `.so`, so the library is built into `hearth`.
3. Copy `tools/linux-x64/clang` to `$SYSROOT/usr/bin/clang`. Blood accepts headers only from beside its compiler.

```sh
export BLOOD_CC="$SYSROOT/usr/bin/clang" BLOOD_DIRECT_LD=0 BLOOD_CPU=x86-64-v2
for app in hearthd:hearthd hearth_cli:hearth-cli hearth:hearth; do
    blood build "${app%%:*}.main" --release --target x86_64-unknown-linux-gnu -o "bin/linux-x64/${app##*:}"
done
```

| Program | glibc | Other shared libraries |
|---|---|---|
| `hearthd` | 2.34 | none |
| `hearth-cli` | 2.34 | none |
| `hearth` | 2.35 | libgcc_s, libwayland-client, libxkbcommon, libxcb, libxcb-randr, libharfbuzz, libfontconfig, libfreetype; a Vulkan driver, and ALSA for voice |
