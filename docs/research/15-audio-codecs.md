# 15. Audio codecs for Hearth voice

## Recommendation
- **v1 codec: G.722 at 64 kbit/s, mono, 16 kHz sampling, 20 ms frames (160 bytes).** It is wideband (50–7000 Hz), low-latency (1.625 ms codec delay), patents expired, and small enough to implement in Blood without C. Budget roughly 600–900 Blood lines including tables and tests, not 100.
- **Keep voice media opaque in the server.** The server relays negotiated codec frames between clients and never decodes in v1. Put encode/decode behind a `Codec` port in clients; this keeps the server binary tiny and lets Opus arrive later without changing the room protocol.
- **Reserve a codec ID and negotiation now** (codec, sample rate, channels, frame duration, reset flag, sequence/timestamp, optional FEC/parity). Support G.722 and raw PCM16 first; keep IDs for Opus, G.711 and IMA ADPCM.
- **Use raw PCM16 only for loopback, tests and local debug.** Do not make it the network default: 16 kHz mono costs 256 kbit/s (640 bytes per 20 ms).
- **Plan an optional Opus adapter behind the same port** for stereo/music, screen-share/game audio and lossy networks. Link or bundle libopus only when that feature is needed; it is BSD-licensed with royalty-free patents.
- **Do not implement LC3.** It is a complex transform codec with Bluetooth SIG/Fraunhofer licensing friction. Do not treat G.722.1 or G.722.2 as G.722: they are different, newer, patent-encumbered codecs.
- G.711 is a reasonable emergency/fallback codec because it is trivial and patent-expired, but its narrowband telephone quality is below the baseline for a 2026 chat product. IMA ADPCM is the smallest codec to implement but is a waveform coder with inferior speech quality at the same 64 kbit/s; keep it as a test/embedded fallback, not the default.

## Comparison
| Codec | Config and payload | Codec delay | Quality | Patent/license | Complexity in Blood |
|---|---|---|---|---|---|
| Raw PCM16 | 16 kHz mono 256 kbit/s (640 B/20 ms); 48 kHz mono 768 kbit/s (1920 B) | 0 | Transparent; huge bandwidth | None | Trivial |
| G.711 A/µ-law | 8 kHz, 64 kbit/s, 160 B/20 ms | 0.125 ms | Narrowband 3.4 kHz; MOS 3.00 in [10] (nominal E-model higher) | Core patents expired | ~50 lines |
| IMA ADPCM | 4 bit/sample: 32 kbit/s at 8 kHz (80 B/20 ms), 64 kbit/s at 16 kHz (160 B) | ~0 | Simple waveform coder; below G.722 at equal rate; no perceptual model | Public 1992 spec [4]; no known active patents, patent search not done: UNVERIFIED | ~60 lines + tables |
| G.722 | 16 kHz sample, 48/56/64 kbit/s; 64 kbit/s = 160 B/20 ms | 1.625 ms [2] | Wideband speech; MOS 3.82 at 64 kbit/s vs 4.24 clean wideband in [10] | 1988 core patents expired; see risks | ~600–900 lines |
| LC3 | 8–48 kHz, 7.5/10 ms frames, 16–320 kbit/s/channel at 10 ms (20–400 B/frame) | 11.5 ms total at 7.5 ms; 12.5 ms at 10 ms [11] | Good speech/music; OpenACE POLQA 2.98/4.44/4.64 at 16/32/64 kbit/s [9] | Bluetooth PCLA/spec restrictions; Fraunhofer LC3plus licence, e.g. €0.07/end-user unit [13] | Very large |
| Opus | 6–510 kbit/s, 2.5–60 ms frames; 20 ms = 60–160 B at 24–64 kbit/s | 5–65.2 ms algorithmic [6]; measured libopus 0.9.0 lookahead 6.5 ms default, 2.5 ms restricted-lowdelay | Best overall speech/music; OpenACE POLQA 4.03/4.56/4.57 at 16/32/64 kbit/s [9] | BSD reference; royalty-free patent terms [7] | Requires libopus via FFI or a large port |

Notes: delays are codec-only; add packetization and jitter buffer. With 20 ms packets, G.722 total codec+packetization is about 21.6 ms; Opus total is about 26.5 ms (20 ms frame + measured 6.5 ms lookahead). For G.722 RTP, the RTP clock is 8 kHz even though audio is sampled at 16 kHz; this historical quirk is mandatory [5].

## Exact IMA ADPCM outline
Tables (16-bit IMA/DVI variant):
```
STEP[89] = 7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767
IDX[8] = -1,-1,-1,-1,2,4,6,8
```
Decoder and encoder (all arithmetic is signed 32-bit integer; clamp predicate):
```
decode(nibble, pred, idx):
  step = STEP[idx]
  diff = step >> 3
  if nibble & 4: diff += step
  if nibble & 2: diff += step >> 1
  if nibble & 1: diff += step >> 2
  pred = clamp(pred + (-diff if nibble & 8 else diff), -32768, 32767)
  idx = clamp(idx + IDX[nibble & 7], 0, 88)
  return pred, idx

encode(sample, pred, idx):
  step = STEP[idx]
  delta = sample - pred
  code = 8 if delta < 0 else 0
  delta = abs(delta)
  if delta >= step: code |= 4; delta -= step
  if delta >= step >> 1: code |= 2; delta -= step >> 1
  if delta >= step >> 2: code |= 1
  pred, idx = decode(code, pred, idx)
  return code, pred, idx
```
Packing is container-specific: RFC 3551 DVI4 puts the first sample in the high nibble (`byte = c0 << 4 | c1`), whereas Microsoft WAV IMA packs the low nibble first (`c0 | c1 << 4`) and uses 4-byte per-channel headers (`int16 predictor`, `uint8 index`, `uint8 reserved=0`, then 1 + 2·payload_bytes samples) [5][17]. Do not interchange them. For Hearth, define nibble order and header explicitly if IMA is ever used; the default wire codec is G.722.

Known-answer test (start `pred=0, idx=0`): PCM16 `[2364,5109,7076,7966,7643,6156,3732,741]` → nibbles `[7,7,7,7,7,7,7,12]`. DVI4/high-nibble-first bytes: `77 77 77 7c`; WAV/low-nibble-first bytes: `77 77 77 c7`. Decoded samples: `[11,41,104,240,533,1164,2521,775]`, end state `(775,58)`. Cross-checked in DVI4 order against Python 3.12 `audioop.lin2adpcm`/`adpcm2lin` on 2026-12-27.

## G.722 implementation outline and test vectors
1. 16 kHz input → 24-tap transmit QMF analysis → two 8 kHz subbands: low 0–4 kHz and high 4–7 kHz.
2. Encode low band with 6-bit ADPCM and high band with 2-bit ADPCM at 64 kbit/s (5/4 low bits at 56/48 kbit/s); each band has its own adaptive pole/zero predictor and scale state, updated by the normative G.722 blocks—not a simple IMA coder. Pack each octet as `(ihigh << 6) | ilow`; the high-band MSB is the first transmitted bit [5].
3. Decoder mirrors quantizer, scale/predictor updates, then 24-tap receive QMF synthesis to 16 kHz. Full coefficients, quantizer decision levels and predictor blocks are in ITU-T G.722 clauses 3–6 [1]; port from the G.191 `G722` reference only after checking its licence, and validate bit-exactly before use.

Test vector sources:
- **G.722 official:** ITU-T G.722 Appendix II (03/87) digital test sequences and the G.191 `G722` ANSI-C module [3]. The public ITU sigdb page now redirects to MyWorkspace login (verified 2026-12-27); an ITU account or a licensed mirror is needed.
- **G.722 independent oracle:** FFmpeg's `adpcm_g722` encoder/decoder is installed here and can generate/compare 20 ms frames offline; only the ITU vectors prove conformance. Reference C size in WebRTC/SpandSP is 429 encoder + 399 decoder lines including tables/comments [16].
- **IMA ADPCM:** the IMA/DVI specification [4] is the primary algorithm source; libsndfile's `src/ima_oki_adpcm.c` and its test vectors are useful for the OKI variant, but do not mistake OKI for the 16-bit IMA variant.
- **Opus:** official test vectors and SHA-1 list in RFC 6716 Appendix A.4 and [8].

## Evidence
- [1] G.722 spec, 2012 edition and 1988 edition: https://www.itu.int/rec/T-REC-G.722-201209-I/en and https://www.itu.int/rec/T-REC-G.722-198811-S/en
- [2] G.722 delay 1.625 ms, ~10 MIPS, 6/5/4 + 2 bit split: ITU HSTP-MCTB (2016) http://www.itu.int/dms_pub/itu-t/opb/tut/T-TUT-IPTV-2016-MCTB-PDF-E.pdf and ETSI EN 300 175-8 https://www.etsi.org/deliver/etsi_en/300100_300199/30017508/02.09.01_60/en_30017508v020901p.pdf
- [3] G.722 Appendix II / G.191: https://www.itu.int/rec/T-REC-G.722-198703-S!AppII , https://www.itu.int/rec/T-REC-G.191/en , sigdb https://www.itu.int/net/ITU-T/sigdb/speaudio/AudioForm-s.aspx?val=111722
- [4] IMA ADPCM spec: https://www.cs.columbia.edu/~hgs/audio/dvi/IMA_ADPCM.pdf ; [17] Microsoft WAV IMA layout: https://wiki.multimedia.cx/index.php/Microsoft_IMA_ADPCM ; libsndfile OKI reference/tests: https://github.com/libsndfile/libsndfile/blob/master/src/ima_oki_adpcm.c
- [5] RFC 3551 (RTP G.722/DVI4): https://www.rfc-editor.org/rfc/rfc3551.txt ; [6] RFC 6716 (Opus): https://www.rfc-editor.org/rfc/rfc6716.txt
- [7] Opus licensing: https://www.opus-codec.org/license ; [8] test vectors: https://opus-codec.org/testvectors/
- [9] OpenACE benchmark (2024): https://arxiv.org/html/2409.08374v2 ; [10] Möller 2013 MOS table: https://www.isca-archive.org/interspeech_2013/moller13_interspeech.pdf
- [11] LC3 specification: https://www.bluetooth.com/specifications/specs/low-complexity-communication-codec-1-0-1 ; [12] liblc3: https://github.com/google/liblc3 ; [13] Fraunhofer licensing: https://www.iis.fraunhofer.de/en/ff/amm/lizenz/patent.html
- [14] G.711: https://www.itu.int/rec/T-REC-G.711 ; [15] expired-patent discussion: https://lists.wireshark.org/archives/wireshark-dev/200810/msg00166.html
- [16] WebRTC G.722 reference source: https://webrtc.googlesource.com/src/+/lkgr/modules/third_party/g722/g722_encode.c and https://webrtc.googlesource.com/src/+/lkgr/modules/third_party/g722/g722_decode.c

## Risks
- **Biggest risk: packet loss and codec state.** G.722's adaptive predictor is stateful and the main body has no mandatory PLC. A lost packet causes decoder state drift and an audible artifact until resynchronisation. Build jitter buffer + simple repeat/fade PLC and test at 1–5–10% loss; if that is not acceptable, accelerate the Opus adapter. G.722 has optional ITU PLC appendices, but their licensing and implementation cost are not evaluated here (UNVERIFIED).
- **G.722 implementation effort is real.** The QMF and predictor tables must be bit-exact; a near miss may still sound like audio and fail conformance. Budget tests against ITU vectors or FFmpeg from the first day. My line estimate is derived from the 828-line C reference [16], not from a Blood spike.
- **Patent/licence caveat.** G.711/G.722 are old enough that core patents are expired, but I did not obtain legal advice or a current patent search. IMA ADPCM's patent status is UNVERIFIED. LC3 is the opposite: the Bluetooth spec is restricted by the SIG PCLA, and Fraunhofer licenses LC3/LC3plus patents.
- **Opus dependency trade-off.** A locally installed `libopus.so.0.9.0` is 395,360 bytes (measured on this machine 2026-12-27); static linking or FFI adds build and deployment cost. Keep it behind the codec port and make it optional. LC3 is not worth this cost for v1.
- **No stereo/music in v1.** G.722 is mono speech. Game streaming, screen-share audio and music need Opus or another stereo/fullband codec; reserve the protocol fields now so adding it does not require a wire break.
