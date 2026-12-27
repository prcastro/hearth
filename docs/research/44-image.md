# 44 — pkg/image + pkg/ui: decode, resize, and show images
## Recommendation
Use `pkg/image` for all client-side raster work and hand its RGBA8 output directly to `pkg/ui`
via `Window.upload_image`. It is pure Blood (no FFI/libpng/libjpeg C deps), decodes PNG, JPEG,
GIF, WebP, BMP, QOI and PPM, resizes/resamples, and has explicit pre-allocation pixel/chunk
limits. Always pass a `Caps` (default 32M px / 4096 chunks) for untrusted attachments; call
`image.inspect`/`probe` first if you need the header before allocating. Decode off the UI
thread and downscale to display size with `resize`/`resample` or `LodCache` before uploading.
`upload_image` is for static messages/avatars; external slots (`upload_external`) are for live video.
## Exact calls and UI handoff
- Decode: `image.decode(bytes: [u8], caps: image.Caps) -> Image fails { image.Error }`
  (`decode.blood:58`). `Image { w: u32, h: u32, pixels: Vec<u8> }` is tightly packed
  straight-alpha sRGB RGBA8, top-to-bottom; no EXIF rotation, gamma, ICC or matte
  (`README.md:3-4`, `types.blood:65-68`). `decode_into` appends into a reusable Vec.
- Inspect: `image.inspect(bytes, caps) -> Header fails { Error }`, `image.probe(...) ->
  Option<Header>` (`probe.blood:46,91`); `Header` has format, w, h, channels, has_alpha.
- Resize: `resize(view Image, w: u32, h: u32)` (premultiplied Lanczos3) and
  `resize_with_cap(..., max_pixels)` (`resize.blood:389-393`). Pillow-compatible:
  `resample(view Image, w, h, .Nearest|.Box|.Bilinear|.Hamming|.Bicubic|.Lanczos|.Mks2013|.Mks2021)`
  (`resample.blood:406`). `flatten_rgba(src, 0xffffff)` composites alpha for JPEG.
- LOD cache: `lod_for(w,h,tw,th)` picks 128..4096 tiers; `LodCache.load(bytes,tw,th,caps)`
  returns `LodKey`; defaults 64 MiB / 128 entries (`lod.blood:6,61-67,136`).
- Encode (tests/thumbnails): `png_encode`, `jpeg_encode(src,quality 1..100)`, `jpeg_encode_420`,
  `gif_encode` (<=256 exact colors, alpha 0/255), `webp_encode` (lossless VP8L, <=16384/side)
  (`decode.blood:3`, `jpeg.blood:3`, `webp/encode.blood:1008`, `README.md:12-27`). GIF
  animation: `gif_open(bytes,caps)`, `gif_next(bytes,mut reader) -> Option<GifFrame>`,
  `reader.frame()` composed canvas (`gif.blood:453,571`). `decode` gets first frame only.
- `image.normalize(bytes, Limits)` never raises; defaults 2000x2000, base64 <=5,242,880 B,
  auto-resize on; returns `Unchanged|Content{bytes,mime}|SizeError|DecodeError|Unsupported`
  (`normalize.blood:116`, `types.blood:51-59`).
- UI upload: `sh.upload_image(rgba: [u8], w: u64, h: u64) -> ui.ImageId` (straight-alpha sRGB
  RGBA8), `replace_image`, `release_image`; `ImageId.none()` is 0 (`window/shell.blood:936-954`).
  Draw with `v.image(key, ui.Size { w, h }, id)` (`view.blood:2935`). Static image slots:
  `MAX_IMAGES = 256` (`linux/wgpu_linux.c:54`); side <= adapter maxTextureDimension2D capped
  at `UI_MAX_IMAGE_DIM = 16384` (`ui_linux.h:135`, `wgpu_linux.c:839,989`); release old ids.
- Live textures: `ui.ExternalSlot.new(1..64)` (`MAX_EXTERNAL=64`, `gpu/abi.blood:630-642`),
  `sh.upload_external(slot,pixels,w,h,.Rgba8|.Bgra8)` (side <=16384, `shell.blood:1048`),
  `ImageId.external(slot)`, `clear_external(slot)` when done.
## Limits and decode bombs (source + verified)
- `Caps.default()`: max_pixels 32,000,000, max_chunks 4,096 (`types.blood:4-5,34-39`).
  `MAX_RASTER_PIXELS = 67,108,864` (256 MiB RGBA) is an absolute ceiling even if the caller
  raises `max_pixels` (`types.blood:5`, `pixels.blood:14-19`).
- Dimensions are checked before pixel allocation by `new_header` (`probe.blood:28-31`) and
  `pixel_bytes` (`pixels.blood:14-19`). PNG raw size <= 268,435,456 B and compressed IDAT
  staging <= 269,484,032 B (`png.blood:21,626,651`). JPEG padded MCU grids <= 536,870,912 B
  before allocation (`jpeg/parse.blood:350-363`). GIF canvas checked at the 13-byte header,
  each frame `w*h` checked before its index buffer (`gif.blood:217-231,500-504`). WebP
  VP8/VP8L/VP8X dims checked before decode; VP8L/table allocations bounded by
  `PLAN_BYTES = 64 MiB` (`webp/lossless.blood:206,236,242`, `probe.blood:437-457`).
- PNG/WebP chunks, JPEG markers, GIF blocks/sub-blocks count against `max_chunks`
  (`probe.blood:174,190`, `gif.blood:261,462`). Resize/resample allocate output only after
  `pixel_bytes(...,max_pixels)`; coefficient plans are bounded at 64 MiB (`resize.blood:58`,
  `resample/plan.blood:111`), scratch 16 MiB (`resize.blood:197`). `resample` enforces
  `DEFAULT_MAX_PIXELS` (32M), not a custom cap (`resample.blood:408-409`).
- Verified in the spike (`imgspike/main.blood`, release): 33-byte PNG signature+IHDR claiming
  60000x60000 -> `PixelLimit` (3) without allocating; valid 32x32 PNG with `Caps { max_pixels:
  100 }` -> `PixelLimit`; 30-byte truncated PNG -> `Malformed` (1); `b"not an image"` ->
  `Unsupported` (2); `probe` -> `None` for bomb, `Some` for valid PNG. `fuzz_tests.blood:25-50`
  asserts every truncated/bit-flipped input returns a bounded typed error.
## Spike: exact manifest, code, measurements
Working dir `/tmp/opencode/hearth-r/44/bsrc` (local copy of Blood source with `imgspike`
added to `workspace.blood` members). Exact `imgspike/package.blood`:
```blood
Package {
    name: "imgspike"
    entry: "imgspike.main"
    caps: [.Stdio]
    deps: [Dep { name: "image" }, Dep { name: "ui", allow_ffi: true }]
}
```
Workspace member needs no `allow_callbacks`; `image` declares `caps: []`, `ui` owns its FFI; build
env `BLOOD_CC=/home/ubuntu/dev/hearth/tools/cc`, `PATH=$HOME/.blood/toolchains/v0.0.25:$PATH`.
Verified working code (core of `/tmp/opencode/hearth-r/44/bsrc/imgspike/main.blood`):
```blood
@derive(Copy) pub struct State { png: ui.ImageId, jpg: ui.ImageId, gif: ui.ImageId, webp: ui.ImageId }
priv fn draw(s: State, mut v: ui.View<Msg>) {
    v.col("root", ui.Box { pad: ui.Insets.all(16.0), gap: 12.0 }) { mut v =>
        v.row("media", ui.Box { h: .Hug, gap: 12.0 }) { mut v =>
            v.image("png", ui.Size { w: 128.0, h: 96.0 }, s.png)
            v.image("jpg", ui.Size { w: 128.0, h: 96.0 }, s.jpg)
            v.image("gif", ui.Size { w: 128.0, h: 96.0 }, s.gif)
            v.image("webp", ui.Size { w: 128.0, h: 96.0 }, s.webp)
        }
    }
}
priv fn on(mut s: State, move msg: Msg, move cmds: ui.Cmds<Msg>) -> ui.Cmds<Msg> { cmds }
let decoded = image.decode(bytes, image.Caps.default())?
let resized = image.resize(decoded, 128u32, 96u32)?
let sh = ui.Window.open(640.0, 280.0, "imgspike", ui.tokens.Theme.Dark, ui.SurfaceMode.Standard {})
let id = sh.upload_image(resized.pixels.view_of(), 128u64, 96u64)
let scene = ui.Scene.new<Msg>(640.0, 280.0)
ui.Window.run_with(mut sh, mut scene, mut state, 16u64, draw, on)
```
Run: `./final-stripped --headless-render out.png --frames 16` -> exit 0, saved `out.png`
(55,807 B, 640x280@2x), last frame 4 images, 1 text run, GPU submit 1.68 ms, wall 0.18 s.
Measured Linux aarch64 (16 shared cores), default release build:
- Cold, fresh empty `BLOOD_CACHE_DIR`: **20.43 s**; warm rebuild: **9.2–11.0 s**
  (9.92, 9.21, 11.03, 9.57 s; profile: lib_llvm 3.06 s, link 1.57 s, emit 0.67 s); first
  build in shared existing cache: 55.12 s.
- Binary: **2,299,376 B (2.2 MiB)**, already stripped (`strip` changes nothing), ELF ARM
  aarch64 PIE, dynamic links wayland-client, xkbcommon, xcb, harfbuzz, fontconfig, freetype,
  libc. No-renderer build without `BLOOD_CC` was 1,972,368 B but `--headless-render` fails
  with the missing-wgpu message.
- Decode 32x32 -> resize 128x96 (release, one run): PNG 41 us decode / 2.15 ms first resize
  (105-215 us after), JPEG 56 us, GIF 5 us, WebP 32 us. Encoded: PNG 117, JPEG 688, GIF 137,
  WebP 74 bytes.
## Risks / caveats
- **Standalone `blood pkg add ui` failed to build in 0.0.25** with `BLOOD_CC` pointing at
  `$HOME/.local/wgpu-native`: external-package confinement rejected
  `.../include/webgpu/webgpu.h` as outside the package root (`refused external package ui`).
  Workaround verified: build `ui` as local workspace member, or place wgpu-native under a
  system prefix such as `/usr/local` (UNVERIFIED for external deps).
- Pure Blood decode is slower than libpng/libjpeg on huge images; keep it off the UI thread and
  cap `Caps` per source (e.g. 16M px). No EXIF orientation: phone photos display rotated unless
  EXIF is read separately. Animated WebP is first-frame only in `decode`.
- `upload_image` copies a full RGBA texture per call; 32M px = 128 MiB GPU texture. Upload at
  layout size or LOD; 256 slots is a hard per-window cap. `pkg/image` has no FFI
  (`package.blood` caps `[]`), but native `pkg/ui` adds ~2.2 MiB and `libwgpu_native.so`.
  Headless render verified; live Wayland/X11 window not tested here. Large-input decode speed
  beyond source reading is UNVERIFIED beyond cases measured above.
