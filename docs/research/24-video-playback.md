# 24. Video playback in the native client

## Recommendation

Use the system `ffmpeg` and `ffprobe` binaries as subprocesses in v1, behind a media port. Do not link a codec library, mpv, GStreamer or Vulkan in v1. The UI talks only to typed port calls; the `FfmpegMedia` adapter owns process spawn, pipe reading, seeking and shutdown.

- `probe`: one-shot `ffprobe -print_format json`; parse streams and format into `MediaInfo`.
- `poster`: one-shot `ffmpeg` to JPEG bytes; hand to `pkg/image` and `pkg/ui`.
- `play`: two long-lived processes (video raw frames on stdout, audio `f32le` on stdout) started with the same `-ss`. Video frames go into a small bounded ring buffer where newest wins, never an unbounded queue.
- `seek`/`stop`: kill and respawn. Debounce scrub requests; fall back to the cached poster or a filmstrip while seeking.
- Feature-detect `ffmpeg`/`ffprobe` once at startup. If missing, show the poster and a clear install message; never crash the client.
- Reserve the port for later adapters: hardware decode via VAAPI/Vulkan, libmpv render API, or an in-process decoder. Keep the port in terms of `MediaInfo`, `EncodedImage`, `VideoFrame{width,height,stride,pixfmt,pts_ms}`, `AudioChunk{sample_rate,channels,f32le}` and session commands, not ffmpeg flags.

All commands below were run on Ubuntu arm64 with ffmpeg 6.1.1 against a generated 3 s, 640x360, 30 fps H.264+AAC test clip. Numbers are measured unless marked UNVERIFIED.

## Exact commands

Probe (exit code 1 and empty JSON on a non-media file):

```sh
ffprobe -v error -print_format json -show_format -show_streams /path/file.mp4
```

Read `streams[].codec_type`, `width`, `height`, `avg_frame_rate`, `duration`, `pix_fmt`, and `format.duration`. Do not trust `nb_frames`.

Poster frame as JPEG on stdout (17,551 bytes at 640x360; the same frame as PNG was 50,407 bytes):

```sh
ffmpeg -nostdin -v error -ss 1.0 -i /path/file.mp4 -frames:v 1 -vf scale=-2:360 -f image2pipe -c:v mjpeg -q:v 4 pipe:1
```

Use `-ss 0` or omit `-ss` for the first frame. An input `-ss` before `-i` is fast-seek and frame-accurate in current ffmpeg.

Video frames as raw BGRA on stdout (frame size = `width * height * 4`):

```sh
ffmpeg -nostdin -v error -re -i /path/file.mp4 -an -sn -dn -map 0:v:0 -f rawvideo -pix_fmt bgra pipe:1
```

Measured: 90 frames / 62,208,000 bytes decoded in 0.109 s with no `-re`. With `-re`, first frame arrived at 71 ms and frame 30 at 1.04 s. A 1080p BGRA stream is about 249 MB/s through the pipe; cap output with `-vf scale=-2:720` (about 110 MB/s) or lower for inline thumbnails.

Seek to a time and take one frame:

```sh
ffmpeg -nostdin -v error -ss 1.5 -i /path/file.mp4 -frames:v 1 -f rawvideo -pix_fmt bgra pipe:1
```

Measured spawn + seek 1.0 s + first 640x360 frame: 62 ms; seek 2.5 s: 62 ms. No persistent seek state is needed.

Audio as f32le stereo 48 kHz on stdout (3 s clip produced 1,159,144 bytes, expected 1,152,000 plus encoder padding):

```sh
ffmpeg -nostdin -v error -i /path/file.mp4 -vn -sn -dn -map 0:a:0 -f f32le -ac 2 -ar 48000 pipe:1
```

Add `-re` for real-time pacing. Decoded frame timestamps are not emitted on the rawvideo pipe; `-re` is the v1 clock, and A/V sync between two processes is UNVERIFIED (expect drift on long clips; move to one process with extra fds or libmpv later).

## Options compared

| Option | Verdict | Notes |
| --- | --- | --- |
| ffmpeg subprocess | v1 | No linked deps, crash isolation, plays nearly everything the distro ffmpeg supports, trivial FFI. Costs a copy per frame, ~60 ms seek respawn, and a runtime dependency. |
| libmpv render API | later | Best playback UX: OpenGL FBO rendering, hwdec, A/V clock, subtitles ([render.h](https://github.com/mpv-player/mpv/blob/master/include/mpv/render.h)). Links mpv + FFmpeg + libplacebo, large FFI, bigger binary. mpv is not installed here; UNVERIFIED. |
| GStreamer | no for v1 | Pipeline model fits capture/streaming, not a small chat client. Plugin-registry unpredictability and GObject FFI. Not installed here; UNVERIFIED. |
| Vulkan Video | later | Hardware decode in FFmpeg 6.1 for H.264/HEVC/AV1, 8.0 adds VP9 ([status](https://vjaquez.pages.igalia.com/blog/vulkan-video-status)). Needs driver support and GPU interop; this ffmpeg 6.1.1 lists `vulkan` hwaccel but has no `h264_vulkan`/`hevc_vulkan` decoder. Piping still copies to CPU. |
| Own decoder | no | Years of work and patent exposure; only revisit if we ever ship a constrained codec. |

## Risks

- **ffmpeg missing or too old** is the biggest failure mode: no playback at all. Desktop Linux usually has it, minimal images do not. Detect once, show poster plus install hint, and document it as a runtime dependency. Ship a "system player" escape hatch later.
- **Untrusted media is ffmpeg's attack surface.** Only pass local cache paths, never user URLs (SSRF). Run with `-nostdin -v error`, cap dimensions/duration from probe before playback, add timeouts and kill runaway children; sandbox later.
- **Pipe deadlock and flooding**: the parent must drain both stdout and stderr and kill the child on close; an early reader close makes ffmpeg log broken-pipe errors (observed), which is harmless if intentionally stopped.
- **Bandwidth and CPU**: raw BGRA is 4 bytes/pixel; cap inline video height and the frame rate, drop stale frames.
- **Licensing**: distro ffmpeg builds may be GPL and carry codec patent policy (this one was built `--enable-gpl`); we invoke the system binary rather than linking or bundling it. Bundling ffmpeg later is a distribution and legal decision.
- **Scrubbing**: every seek restarts a process (~60 ms); debounce and use poster/filmstrip previews.

## Sources

- FFmpeg CLI docs: https://ffmpeg.org/ffmpeg.html
- FFmpeg pipe usage: https://ffmpeg-cookbook.com/en/articles/pipe-stdin-stdout
- mpv render API: https://github.com/mpv-player/mpv/blob/master/include/mpv/render.h
- Vulkan Video status (Igalia): https://vjaquez.pages.igalia.com/blog/vulkan-video-status
- FFmpeg 8.0 release notes: https://ffmpeg.org/download.html#release_8.0
