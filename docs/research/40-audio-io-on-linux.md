# 40 Audio I/O on Linux from Blood
## Recommendation
Define one audio port with two streams and fixed 20 ms packets: S16_LE, mono, 48 kHz = 960 frames = 1920 bytes. Keep four backends behind it: `Null` (headless/tests), `File` (record/replay and deterministic tests), `Alsa` (real devices), and `Pipe` (`pw-cat`/`arecord` fallback).
Use **dlopen of `libasound.so.2`** as the primary real-device backend: it compiles with only the C library, needs no `libasound2-dev`, and lets the client start without sound. Keep direct `extern service` libasound as an optional build path; use subprocess tools only as fallback. This matches Hearth's "few external dependencies, tiny binary" constraint best.
## Verified code and manifests
Complete working packages (checked, linted, run): `/tmp/opencode/hearth-r/40/{alsa_direct,alsa_dlopen,audio_spike}/`.

`alsa_dlopen/package.blood` (no `-lasound`):
```blood
Package {
    name: "alsa_dlopen"
    entry: "alsa_dlopen.main"
    ffi: Ffi {
        symbols: ["dlopen", "dlsym", "dlclose", "dlerror", "@indirect"]
        linux: Link { libs: ["dl"] }
    }
}
```
`alsa_dlopen/alsa_dlopen.blood` core (exact):
```blood
pub extern service Dl {
    fn dlopen(path: std.ffi.CStr, flags: i32) -> u64 = "dlopen";
    fn dlsym(handle: u64, name: std.ffi.CStr) -> u64 = "dlsym";
    fn dlclose(handle: u64) -> i32 = "dlclose";
    fn dlerror() -> std.ffi.CStr = "dlerror";
}
pub extern service AlsaDyn {
    @indirect fn pcm_open(fp: u64, @ptr mut pcm: [u64], name: std.ffi.CStr, stream: i32, mode: i32) -> i32;
    @indirect fn pcm_close(fp: u64, pcm: u64) -> i32;
    @indirect fn pcm_set_params(fp: u64, pcm: u64, format: i32, access: i32, channels: u32, rate: u32, soft_resample: i32, latency_us: u32) -> i32;
    @indirect fn pcm_writei(fp: u64, pcm: u64, @ptr buffer: [u8], frames: u64) -> i64;
    @indirect fn pcm_readi(fp: u64, pcm: u64, @ptr mut buffer: [u8], frames: u64) -> i64;
    @indirect fn strerror(fp: u64, err: i32) -> std.ffi.CStr;
}
```
Call pattern (nested `provide` is required, verified error: "wrap it in an outer `provide { std.Unsafe }`; listing both in one `provide` is not enough"):
```blood
provide { std.Unsafe } {
    provide { Dl, AlsaDyn } {
        let lib = Dl.dlopen(std.ffi.cstr_static("libasound.so.2"), 2)
        let f_open = Dl.dlsym(lib, std.ffi.cstr_static("snd_pcm_open"))
        let f_params = Dl.dlsym(lib, std.ffi.cstr_static("snd_pcm_set_params"))
        let f_read = Dl.dlsym(lib, std.ffi.cstr_static("snd_pcm_readi"))
        let f_write = Dl.dlsym(lib, std.ffi.cstr_static("snd_pcm_writei"))
        let f_close = Dl.dlsym(lib, std.ffi.cstr_static("snd_pcm_close"))
        let cap: [u64; 1] = [0; 1]
        let rc = AlsaDyn.pcm_open(f_open, mut cap, std.ffi.cstr_static("null"), 1, 0)
        let rc2 = AlsaDyn.pcm_set_params(f_params, cap[0], 2, 3, 1, 48000, 1, 20000)
        let buf: [u8; 1920] = [0; 1920]
        let got = AlsaDyn.pcm_readi(f_read, cap[0], mut buf, 960)
        let wrote = AlsaDyn.pcm_writei(f_write, cap[0], buf, 960)
        let _ = AlsaDyn.pcm_close(f_close, cap[0])
    }
}
```
Direct `alsa_direct/package.blood`:
```blood
Package {
    name: "alsa_direct"
    entry: "alsa_direct.main"
    ffi: Ffi {
        symbols: ["snd_pcm_open", "snd_pcm_close", "snd_pcm_set_params", "snd_pcm_writei", "snd_pcm_readi", "snd_pcm_recover", "snd_pcm_prepare", "snd_pcm_drain", "snd_pcm_drop", "snd_strerror"]
        linux: Link { libs: ["asound"] }
    }
}
```
Direct ops in `alsa_direct.blood` (same args plus `= "c_symbol"`):
```blood
pub extern service Alsa {
    fn pcm_open(@ptr mut pcm: [u64], name: std.ffi.CStr, stream: i32, mode: i32) -> i32 = "snd_pcm_open";
    fn pcm_close(pcm: u64) -> i32 = "snd_pcm_close";
    fn pcm_set_params(pcm: u64, format: i32, access: i32, channels: u32, rate: u32, soft_resample: i32, latency_us: u32) -> i32 = "snd_pcm_set_params";
    fn pcm_writei(pcm: u64, @ptr buffer: [u8], frames: u64) -> i64 = "snd_pcm_writei";
    fn pcm_readi(pcm: u64, @ptr mut buffer: [u8], frames: u64) -> i64 = "snd_pcm_readi";
    fn pcm_recover(pcm: u64, err: i32, silent: i32) -> i32 = "snd_pcm_recover";
    fn pcm_prepare(pcm: u64) -> i32 = "snd_pcm_prepare";
    fn pcm_drain(pcm: u64) -> i32 = "snd_pcm_drain";
    fn pcm_drop(pcm: u64) -> i32 = "snd_pcm_drop";
    fn strerror(err: i32) -> std.ffi.CStr = "snd_strerror";
}
```
FFI rules that mattered: `snd_pcm_open` takes `snd_pcm_t **`, passed as `@ptr mut pcm: [u64]`; `readi`/`writei` need `@ptr` on the buffer plus a separate `u64` frame count, else Blood passes `(ptr,len)`; enum ints are `PLAYBACK=0`, `CAPTURE=1`, `S16_LE=2`, `RW_INTERLEAVED=3`; `snd_pcm_sframes_t` is `i64`, `snd_pcm_uframes_t` is `u64`; strings are static `std.ffi.cstr_static("...")`. Use `snd_pcm_recover(pcm, err, 0)` on negative read/write returns. Sources: `/usr/include/alsa/pcm.h:521,530,567,568,673,674`, `/tmp/opencode/blood-src-0.0.25/docs/guide/ffi.md:3-19`.

Null/File devices live in `audio_spike/audio_spike.blood` (`caps: [.Fs, .Process, .Stdio]`): `NullDevice` zero-fills capture packets and counts played/read frames; `FileSink` opens `.Truncate` and writes raw packets through `std.sys.Fs`; `FileSource` opens `.Read` and reassembles one 1920-byte packet with `Fs.read_some`; `defer sink.close()` satisfies Blood's linear `std.os.Fd` checker on every `?` path. `audio_spike/package.blood`:
```blood
Package {
    name: "audio_spike"
    entry: "audio_spike.main"
    caps: [.Fs, .Process, .Stdio]
}
```
`audio_spike` has a `blood test` passing one packet through Null and File (MemFs), and `blood run` prints:
```text
null read=1920 write=1920
file write=1920 read=1920 match=true
pipe capture bytes=1920
pipe playback echoed=1920
pw-cat=NotFound arecord=NotFound
```
Pipe code uses `std.sys.spawn_io(cmd, std.sys.SpawnOptions.piped())`, `IoChild.write_all`, `close_stdin`, `read_stdout_within(mut bytes, timeout_ns)`, and `defer child.abort()` (`/tmp/opencode/blood-src-0.0.25/std/sys/process/capture.blood:412,493,554,569,745`).
Commands to use when tools exist (not executed here): capture `pw-cat --record --raw --rate=48000 --channels=1 --format=s16 -`, playback `pw-cat --playback --raw --rate=48000 --channels=1 --format=s16 -`, ALSA capture `arecord -q -t raw -f S16_LE -r 48000 -c 1 -`, playback `aplay -q -t raw -f S16_LE -r 48000 -c 1 -` ([pw-cat man page](https://docs.pipewire.org/page_man_pw-cat_1.html), [arecord man page](https://manpages.debian.org/unstable/alsa-utils/arecord.1.en.html)).
## Measurements (Linux arm64, shared 16-core host, release build)

| package | cold build (empty cache) | warm build | release size | `strip` size | NEEDED |
|---|---:|---:|---:|---:|---|
| `alsa_direct` | 1.42 s | 0.10 s | 114,832 B | 114,824 B | libasound.so.2, libc.so.6 |
| `alsa_dlopen` | 1.45 s | 0.17 s | 113,304 B | 113,296 B | libc.so.6 |
| `audio_spike` | 2.33 s | 0.33 s | 417,792 B | 417,792 B | libc.so.6 |

Cold = fresh empty `XDG_CACHE_HOME`; warm = repeat in same cache. Blood release binaries are already stripped; `strip` changed at most 8 bytes. `ldd` on `/usr/lib/aarch64-linux-gnu/libasound.so.2.0.0`: 1,182,176 B system library (not bundled).
## Risks
- UNVERIFIED on real hardware: this host has no `/dev/snd` and no `pw-cat`/`arecord`. Only ALSA's built-in `null` plugin was exercised (direct and dlopen both read/wrote 960 frames); `default` failed cleanly with `-2 No such file or directory`. Latency, underruns, `snd_pcm_recover`, device clock drift, suspend/resume, and actual `pw-cat`/`arecord` commands were not tested.
- UNVERIFIED real-device parameters: `snd_pcm_set_params(..., soft_resample=1, latency_us=20000)` may pick a different period/buffer than requested; query real values (`snd_pcm_get_params`) or use full hw_params before relying on 20 ms cadence. Simple API is fine for v1 voice.
- Dlopen costs: hand-written ABI must stay in sync with libasound; load a fixed soname (`libasound.so.2`) rather than an environment path. On glibc <2.34, `-ldl` is needed (`linux: Link { libs: ["dl"] }` compiled here but was unneeded on glibc 2.39; UNVERIFIED on old glibc). Missing library or symbol must degrade to Null/Pipe, never trap.
- Subprocess fallback adds ~304 KB to the binary (Process/Fs vs dlopen), two extra processes, pipes/copies, and dependency on `pipewire-bin`/`alsa-utils`; tool absence is verified, real performance is UNVERIFIED. Pass `--raw` or pw-cat emits AU to stdout. Capture stderr/drain it to avoid hangs.
- ALSA prints `ALSA lib ...` diagnostics to stderr when no card exists; silence later with `snd_lib_error_set_handler` if the UI owns stderr.
- `snd_pcm_t` handles are not thread-safe: one audio thread must own a device and exchange packets with the UI/network through bounded channels; no lock inside the device layer.
- `FileSource.read_packet` returns a short packet at EOF; callers must handle partial frames. `FileSink` writes unbuffered with no fsync, and raw files carry no header, so store sample format/rate separately.
- UNVERIFIED: PipeWire/PulseAudio device naming and permissions; `null` PCM may be absent on minimal ALSA configs. Keep `Null` as the always-available default when no backend opens.
