# 52: Louder speech, microphone noise and the next media transport

## Decision

Keep the UDP relay. Send mono Opus at 48 kHz in 20 ms packets. Level the microphone before encoding and offer RNNoise before the leveler. Keep those two steps specific to speech. System audio, games and screen shares need their own capture paths.

This updates the recommendations in [15](15-audio-codecs.md) and [41](41-pkg-audio-voice.md). Under the [compatibility policy](../DECISIONS.md#backward-compatibility-owner-decision-2026-12-28), we can switch all callers together. The server can already forward Opus. Keeping two codecs would require agreeing on one per room or sending two streams.

## What was quiet

At [the original microphone](https://github.com/prcastro/hearth/blob/1a25183/pkg/call/microphone.blood), the gate could only attenuate. Once open it let the keyboard through with the voice. Mixing a single quiet source at unity left it quiet. On the recorded speech below, the original gate, resampling, G.722 round trip and mix changed active level by 0.00 dB. Opus alone (libopus 1.4, VOIP, 32 kbit/s) changed it by −0.27 dB. Neither supplies the gain needed for [#11](https://github.com/prcastro/hearth/issues/11).

Use the peak and energy in the 960 samples already available to adjust gain without buffering another frame. Apply the [microphone volume](https://github.com/prcastro/hearth/pull/30) after automatic leveling so the leveler cannot undo a manual adjustment. Limit peaks before encoding and keep the existing soft limit on the sum of simultaneous speakers. Use activity to decide **when to send a whole frame** and allow time for word endings. Multiplying samples by a new attack envelope on each onset risks losing consonants. See [the leveler](../../pkg/voice/leveler.blood) and [WebRTC's gain controller settings](https://webrtc.googlesource.com/src/+/refs/heads/main/api/audio/audio_processing.h).

## Codec and cost

| Option | Trade-off for Hearth |
|---|---|
| G.722 | 160 bytes every 20 ms, 16 kHz audio, 2.67 ms measured alignment delay through both resamplers and the codec. Small and already implemented. |
| Opus | Variable size, 32 kbit/s target, 6.5 ms lookahead in the VOIP test. Matches the devices, covers a wider audio band and supplies per-speaker packet loss concealment. Also mandatory in WebRTC audio endpoints. |
| Raw PCM | A single 20 ms mono frame at 48 kHz takes 1,920 bytes before headers. Hearth caps an entire datagram at 1,200. |

Select [libopus](https://opus-codec.org/docs/opus_api-1.6/) with constrained VBR and a 256-byte cap to fit a [jitter slot](../../pkg/voice/jitter.blood). A 10 ms packet could save capture time but doubles packet and header rates and changes the playout cadence. Start with 20 ms. Avoid a second silence decision inside Opus and use its lost-packet decoder on gaps. In-band FEC would require the receiver to use the *next* packet to recover the previous one. Revisit with loss traces. Sources: [RFC 6716](https://www.rfc-editor.org/rfc/rfc6716), [Opus RTP clock and packetization](https://www.rfc-editor.org/rfc/rfc7587#section-4), [WebRTC audio requirements](https://www.rfc-editor.org/rfc/rfc7874#section-3), [encoder controls](https://github.com/xiph/opus/blob/v1.6.1/include/opus_defines.h) and [decoder API](https://github.com/xiph/opus/blob/v1.6.1/include/opus.h).

## Suppression during speech

[RNNoise](https://github.com/xiph/rnnoise/tree/70f1d256acd4b34a572f999a05c87bf00b67730d) combines pitch filtering and learned frequency-band gains. Its training includes foreground noise such as typing. The [implementation](https://github.com/xiph/rnnoise/blob/70f1d256acd4b34a572f999a05c87bf00b67730d/src/denoise.c) processes 480 samples at a time but the overlap and delayed spectrum together cost about **20 ms**. It needs continuous input even between words. Reset the state at a mute or device boundary so buffered audio cannot leak into the next utterance.

An arm64 Linux comparison of the suppressors alone, using the small model where available:

| Xiph revision | Aligned delay | Fan | Typing | Both |
|---|---:|---:|---:|---:|
| [v0.1.1](https://github.com/xiph/rnnoise/tree/6cbfd53eb348a8d394e0757b4025c6ded34eb2b6) | 10 ms | −4.7 dB | −9.0 dB | −7.1 dB |
| [v0.2](https://github.com/xiph/rnnoise/tree/904a876dce1f9ab8860c0a5000ed151f9f6eef58) | 20 ms | −5.3 dB | −10.1 dB | −7.7 dB |
| [70f1d25](https://github.com/xiph/rnnoise/blob/70f1d256acd4b34a572f999a05c87bf00b67730d/model_version) | 20 ms | −5.2 dB | −16.7 dB | −9.0 dB |

The last model took about 1% of one core in the local standalone run. It improved the typing result and built without the missing `os_support.h` from the v0.2 ARM path. Pin the source and model separately in [the build](../../tools/audio-libs.sh). Suppression first shipped off because of the delay and because the model can remove sustained tones. It is now [on by default](../DECISIONS.md#voice-and-streams). It does not cancel acoustic echo.

Use **Hear yourself** to try suppression before saving. In a 720×480 window the settings scroll, and Tab brings each control into view.

![Voice settings at 720×480 with noise suppression enabled](../images/voice-settings.png)

Other open-source options:

- [SpeexDSP](https://github.com/xiph/speexdsp/blob/SpeexDSP-1.2.1/libspeexdsp/preprocess.c) is small and has a C API. Its statistical noise estimator is attractive for steady noise. For [#12](https://github.com/prcastro/hearth/issues/12) the main risk was transient typing over speech; the learned filter gave a measurable improvement on that case. See the [RNNoise paper](https://arxiv.org/abs/1709.08243) for the comparison with Speex.
- [WebRTC Audio Processing](https://webrtc.googlesource.com/src/+/refs/heads/main/modules/audio_processing/) offers echo cancellation, noise suppression and gain control independently of WebRTC transport. Revisit if speakerphone echo warrants a synchronized playback reference and the [C++ and Abseil build](https://gitlab.freedesktop.org/pulseaudio/webrtc-audio-processing/-/blob/master/meson.build).
- A Blood spectral filter could reuse the FFT. It would still need noise tracking, transient detection and speech quality tests. Use Blood for gain and activity and keep the two third-party libraries behind [the call adapter](../../pkg/call/native_audio.blood).

## How to interpret the measurements

Take five seconds each of LibriSpeech [5703-47212-0000](https://librosa.org/data/audio/5703-47212-0000.ogg) and [3436-172162-0000](https://librosa.org/data/audio/3436-172162-0000.ogg), resample to 48 kHz mono, normalize each to −32 dBFS RMS and add one second of silence at each outer edge. Mix noise at −47 dBFS RMS. Typing: repeat the concatenation of [ESC-50](https://github.com/karolpiczak/ESC-50) clips `1-137-A-32.wav` and `1-53501-A-32.wav`, each normalized first. Fan: a 110 Hz sine plus low-pass white noise (NumPy seed 42, second-order Butterworth at 1.5 kHz, noise RMS 0.7). For both, normalize the sum.

Measure on 20 ms frames where clean speech RMS exceeds 250 in signed 16-bit units. Align the filtered output for delay. Subtract the processed clean recording from the processed mixture and project the difference onto the known noise. Divide by the relative speech gain, estimated by projecting the processed mixture onto the processed clean recording. Negative dB means less of that noise relative to speech. This is a small, signal-specific test. It cannot score all residual noise or replace listening on actual microphones.

The repository test [speech_tests.blood](../../pkg/call/speech_tests.blood) uses a synthetic vowel with moving pitch and resonances, a steady hum and short decaying clicks. It checks the decoded signal during speech and the first and last 60 ms without downloading any recordings.

## Desktop path, including Opus

Feeding the recordings through the microphone helper, matching decoder and one-speaker mix gave these results on Linux arm64. These exclude device buffers, the network, jitter buffering and waiting for the current 20 ms frame to fill.

| Measurement | Original | Opus and leveler | With suppression |
|---|---:|---:|---:|
| Active clean speech, dBFS RMS | −29.35 | −21.10 | −20.89 |
| Peak magnitude on speech scaled to peak at 30,000 | 29,234 | 30,441 | 19,719 |
| Alignment delay | 2.7 ms | 6.4 ms | 26.4 ms |
| Clean speech bytes per transmitted frame | 160 | 78.1 | 75.5 |
| [STOI](https://github.com/mpariente/pystoi), clean | 0.988 | 0.982 | 0.969 |
| STOI, fan | 0.949 | 0.940 | 0.948 |
| STOI, typing | 0.899 | 0.889 | 0.943 |
| STOI, both | 0.907 | 0.899 | 0.937 |

For the Opus comparison, align each output by cross-correlation. Fit the processed clean speech to the processed mixture before projecting the residual onto each noise recording, and normalize for speech gain. Enabling suppression reduced the projected fan component by about **5 dB** and typing by about **15 dB** during speech. All four 60 ms edges of the two quiet utterances remained above their original RMS in both modes. These estimates can miss distortion and changes in phase. Clean speech scored slightly lower with suppression, another reason to offer the choice.

Fast frame-by-frame gain adjustment exaggerated dips and reduced the loud recording's STOI to 0.80. Smoothing speech power, holding gain through short dips and limiting gain increases to about 5 dB/s brought it back to 0.98. After 300 ms of sustained quiet speech, gain can recover even without a silent gap. The leveler aims for 3,000 RMS, caps boost at 5.3× and reserves peak headroom before encoding. With suppression off, sufficiently loud room noise can still be amplified.

Processing and encoding 12 seconds of speech mixed with fan noise and typing took about 0.10 seconds with suppression off and 0.21 seconds with it on. These are elapsed times for one microphone on this machine.

On unmute or when raising the microphone volume from zero, the app reopens hardware capture and resets the processing state to discard queued audio. The jitter buffer protects the first three packets of a new utterance from depth correction. It tolerates one extra buffered frame so a start delayed by a single playback tick does not cut out the next syllable. To check for sustained audio under packet loss, [the two-client test](../../tools/prove-voice.sh) measures the remote tone in 50 ms windows. Measuring a full second as one waveform let phase changes after a dropped packet cancel audible parts of the tone.

In a separate local call without injected loss, two Linux desktops fed the same recording with fan noise and typing through the file audio backend. One used the defaults of the time, with suppression off, and the other loaded `noise_suppression: true` from its settings. Comparing the listener output to the matching offline run, every 20 ms frame above 250 RMS in the decoded reference appeared in order and sample-for-sample: 528 frames with defaults and 313 with suppression. The latter includes fewer frames of background noise. The playout offset shifted by one frame between utterances, so a single alignment across the entire recording would understate the match.

## When to move to WebRTC

For the current native apps, a central server already relays authenticated audio. Replacing that path with [WebRTC](https://www.rfc-editor.org/rfc/rfc8825) would add signaling, [ICE](https://www.rfc-editor.org/rfc/rfc8445), [secure RTP](https://www.rfc-editor.org/rfc/rfc8827) and a new media server integration without addressing microphone levels. Opus and the 48 kHz processing path remain useful if transport changes.

For [screen sharing](https://github.com/prcastro/hearth/issues/19), first test one video track alongside the existing voice call. Use the [desktop portal](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.ScreenCast.html) for source consent on Linux. Test a selective forwarding server such as [Galène](https://github.com/jech/galene) or [LiveKit](https://github.com/livekit/livekit) under competing traffic. Measure text readability, CPU and voice latency as viewers join, lose packets and leave. A small [libdatachannel](https://github.com/paullouisageneau/libdatachannel) client still needs its own capture, encoding and bitrate adaptation. A sidecar changes Hearth's single-server deployment. Decide that trade-off before committing to a server.

Reconsider moving voice too when browser access, multi-party webcams, synchronization or networks that block UDP justify the deployment cost. For remote work, compare direct WebRTC media and [data channels](https://www.rfc-editor.org/rfc/rfc8831) with [QUIC datagrams](https://www.rfc-editor.org/rfc/rfc9221). Measure input-to-display latency separately. Require revocable per-viewer input grants, reliable key releases and fresh pointer positions; joining a voice room must never grant control. See [16](16-game-streaming.md).
