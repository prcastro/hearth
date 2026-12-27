# 41 — pkg/audio for voice: what is usable at zero allocation per frame

## Recommendation

Use `pkg/audio` as the voice DSP toolkit, but own two small pieces it does not provide: a noise gate and an N-input mixer.

Use as-is, zero heap allocation per 20 ms frame after construction:
- `audio.MonoResampler` (48k↔16k streaming) with preallocated input/output buffers and a `Ring`/accumulator to regroup output into fixed 320-sample frames.
- `audio.level_db` / `audio.measure_chunk` for per-frame RMS/dBFS metering (DC-removed).
- `audio.SpeechFramer` / `audio.SpeechFrames` for 16 kHz energy VAD with an adaptive noise floor; `audio.LiveVadEndpoint` as the hysteresis state machine over probabilities.
- `audio.Ring`, `audio.Hp4`, `audio.CytomicSvf` for pre-roll and high-pass/rumble filters; `audio.db_to_lin`, `audio.lin_to_db`, `audio.tau_ms_coeff`, `audio.hermite4`, `audio.fast_*` as zero-alloc building blocks.
- Write our own ~30-line gate (hysteresis + `tau_ms_coeff` one-pole gain) and mixer (tight loop over `[f32]` slices); both were verified allocation-free.

Do not use on the per-frame hot path:
- `audio.mix_resampled`: stereo `Vec` offline helper and allocates a `PolyphaseResampler` bank (`Vec.filled`) whenever rates differ (`pkg/audio/core/resample.blood:453-456`).
- `audio.vad_probs_to_segments`: allocates three `Vec`s per call (`dsp/speech/vad.blood:84-86`); offline only.
- `audio.declick`: allocates bands per call (`dsp/speech/declick.blood:40,186`); offline only.
- `audio.Studio.render_block`: zero-alloc and good for music, but score-driven stereo 48 kHz, not arbitrary live mono peer streams.
- Design voice at 48 kHz mono; only downsample to 16 kHz for VAD/gate analysis. A same-rate path needs no resampler. `MonoResampler` 48k→16k costs 130 µs per 20 ms frame in release (0.65 % of one core per concurrent stream; 50 streams ≈ 32 % of one core), so per-remote-stream 16k output should be avoided unless needed.

## Spike (verified, Blood 0.0.25)

Work dir: `/tmp/opencode/hearth-r/41/spike`. Exact `package.blood`:

```blood
Package {
    name: "spike"
    version: "0.1.0"
    entry: "spike.main"
    deps: [Dep { name: "audio", source: .Blood, caps: [.Fs] }]
}
```

`blood pkg add audio --caps Fs` fetched `audio 0.1.0` at tag `v0.0.25`; `pkg/audio` declares `caps: [.Fs]` (`pkg/audio/package.blood:5`), so the dep entry needs `.Fs` even though the voice core never touches files. No grants were needed. No comments in spike code.

Budgeted zero-allocation frame helper (abridged; full code in `spike_tests.blood` and `main.blood`):

```blood
@budget(max_heap_allocs: 0, max_buffer_copies: 0)
priv fn t_voice_frame(
    mut resampler: audio.MonoResampler,
    mut framer: audio.SpeechFramer,
    mut gate: TGate,
    input48: [f32],
    mut out16: [f32],
    mut mix: [f32],
    voices: [f32],
    n_voices: u64,
) -> f32 {
    let counts = resampler.process(input48, mut out16)
    let lvl = audio.level_db(out16[0..counts.written])
    let any_speech = framer.push(out16[0..counts.written])
    if lvl > -45.0 || any_speech { gate.open = true }
    else if lvl < -55.0 { gate.open = false }
    let target: f32 = if gate.open { 1.0 } else { 0.0 }
    let tau_ms: f32 = if target > gate.gain { 5.0 } else { 15.0 }
    let coeff = audio.tau_ms_coeff(tau_ms, 16_000.0)
    gate.gain = gate.gain + coeff * (target - gate.gain)
    for i in 0..T_OUT {
        let acc: f32 = 0.0
        for v in 0..n_voices { acc += voices[v * T_OUT + i] * 0.5 }
        let s = gate.gain * acc
        mix[i] = if std.f32.is_finite(s) { s } else { 0.0 }
    }
    audio.level_db(mix[0..T_OUT])
}
```

The `@budget` wrapper loops 500 frames of the full pipeline (48k→16k resample, `level_db`, `SpeechFramer`, hysteresis gate + 4-voice mix, `level_db`) with **zero heap allocations and zero buffer copies**; it would trap on the first allocation/copy. Separate budgeted tests cover `MonoResampler`, `Ring`, `SpeechFramer`, `hermite4`, `tau_ms_coeff`, `db_to_lin`, `lin_to_db`.

Commands and results:
- `blood test`: 5 tests, 5 passed (includes the zero-alloc budgets).
- `blood test --release`: 5 tests, 5 passed.
- `blood run --release` on main (10,000 frames = 200 s of 20 ms audio): total 159,252 ns/frame; resample 130,338; `level_db`(16k) 1,507; `SpeechFramer` 1,246; gate+2-voice mix 890; `level_db`(mix) 1,271; remaining ~25 µs is test-tone synthesis outside timers. That is 0.80 % of one core per realtime stream.
- `blood run` (dev): 820,252 ns/frame total; resample 525,784 ns/frame (~5.2× slower than release).
- Build: warm `blood build --release` 2.49 s (0.34 s with `BLOOD_OBJ_CACHE=0`); dev build 0.32 s. Release binary 133,200 bytes; stripped 133,192 bytes. Dev binary 335,544 bytes (stripped 228,544). Cold store-reset build not measured: UNVERIFIED.
- Resampler semantics measured: `latency_samples() == 144` (3 ms at 48k), first 960-sample input frame writes 272 output samples, second and later frames write 320; `flush()` yields the remaining 48 outputs. Output counts therefore vary by ±1 around 320 and must be accumulated (e.g. `Ring`) before fixed-frame transport.
- `level_db` removes DC: a constant 0.1 buffer reads −180 dBFS, so tests/signals must use AC (sine), not DC; this also stops DC mic offset from holding the gate open.
- Filter/VAD evidence: `SpeechFramer` fixed 320-sample (20 ms at 16 kHz, `dsp/speech/pause.blood:7-8,124-174`); adaptive floor constants `dsp/speech/pause.blood:6-15`; `SpeechFrames.measure/classify` `dsp/speech/pause.blood:93-118`; `LiveVadEndpoint` `dsp/speech/vad.blood:223-283`; `MonoResampler` `core/resample.blood:209-419` (phases/radius/cutoff at `:85-98`, 1 phase / radius 144 / 288 taps per output for 48k→16k); `level_db` `dsp/level.blood:52-83`; `Ring` `core/ring.blood:17-147`; `Hp4`/`CytomicSvf` `dsp/filters.blood:28-99,380-407`; `tau_ms_coeff`/`hermite4` `core/fast_math.blood:70,212`.

## Risks and gaps

- No noise gate and no generic voice mixer exist in `pkg/audio` (grep confirms only music/synth "gate" fields). Our own gate/mixer is required and is not upstream-tested; voice quality must be tuned and tested by us.
- No audio→probability VAD model: `LiveVadEndpoint` and `vad_probs_to_segments` consume probabilities only. What ships is an energy/adaptive-floor VAD (`SpeechFramer`/`SpeechFrames`), which is sensitive to noise/music and needs a few frames to seed its floor; a real Silero-style model is external work.
- Resampling dominates CPU and is expensive at scale: 130 µs per 20 ms frame per stream (release). Avoid resampling when rates match; avoid per-listener 16k resampling. There is no cheap anti-aliased polyphase option with fewer taps; `hermite4` alone is 4-tap (aliases on 3:1 downsampling) and is only suitable after filtering or for pitch/up-sampling.
- `MonoResampler` needs streaming bookkeeping: partial output frames, 144-sample latency, tail flush and `reset()` between streams; a naive one-frame-in/one-frame-out assumption loses samples.
- `SpeechFramer`/`PauseSegmenter` allocate one 320-sample `Vec` in `new`; construct before the audio thread and warm up to stay allocation-free. `SpeechFramer` requires exactly 16 kHz mono input.
- `pkg/audio` requires a `.Fs` grant to the dep (for WAV I/O) even when unused; any future packaging that forbids `.Fs` must remove WAV functions or vendor the DSP core. Package is pure Blood with zero C FFI (`pkg/audio/README.md:3-8`).
