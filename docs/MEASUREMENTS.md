# Measurements

Recorded by `tools/measure.sh`. Sizes are stripped release binaries. Times are wall-clock seconds: the cold build uses a fresh `BLOOD_CACHE_DIR`, and the rebuild uses the same cache after appending one line to an app source file and restoring it.

## 2026-12-27 - commit `0df3069122d4f26d740b3867cad729efde04fe40`

No apps under `apps/`; nothing measured.

## 2026-12-28 - commit `3abbb045258d308c8f85bce2c31c7e57cb29cb47`

| App | Stripped bytes | Cold build (s) | Rebuild (s) |
|---|---:|---:|---:|
| hearth | 5641712 | 23.872 | 1.308 |
| hearth-cli | 2492608 | 50.752 | 0.719 |
| hearth-demo | 3347952 | 21.972 | 0.996 |
| hearthd | 6490304 | 26.292 | 1.731 |

## 2026-12-28 - commit `89bd0356829c15ac19bad02e14b8128a6bf21fa4`

Linux arm64, eight build jobs on a shared host. The desktop links Opus and RNNoise statically and uses the system wgpu library. Timings exclude fetching dependencies and compiling the two native libraries.

| App | Stripped bytes | Cold build (s) | Rebuild (s) |
|---|---:|---:|---:|
| hearth | 9759176 | 30.554 | 2.716 |
| hearth-cli | 3167808 | 17.370 | 1.072 |
| hearth-demo | 5315368 | 26.296 | 2.586 |
| hearthd | 7660744 | 43.879 | 27.870 |

## 2026-12-29 - commit `1349966777b00a03bef1eb4b03e47a09ee62a2f4`

Linux arm64, eight build jobs on a shared host. The desktop links Opus, RNNoise and libvpx statically and uses the system wgpu library. Timings exclude fetching dependencies and compiling the three native libraries.

| App | Stripped bytes | Cold build (s) | Rebuild (s) |
|---|---:|---:|---:|
| hearth | 10602960 | 29.392 | 1.577 |
| hearth-cli | 3208032 | 16.005 | 0.772 |
| hearth-demo | 5480936 | 19.710 | 1.178 |
| hearthd | 7680472 | 31.468 | 1.591 |

## 2026-12-31 - commit `1a995ab8a7f254d6d3f6966c783e94c36d5c5bc5`

Linux arm64 on a shared 16-core host, with `BLOOD_JOBSERVER=off` for timing. The desktop uses the system wgpu library and links Opus, RNNoise and libvpx statically. Timings exclude fetching dependencies and compiling those three native libraries. The desktop includes Noto Emoji, Geist Mono, Doto and the Twemoji artwork.

| App | Stripped bytes | Cold build (s) | Rebuild (s) |
|---|---:|---:|---:|
| hearth | 16666656 | 29.335 | 1.875 |
| hearth-cli | 3742040 | 14.398 | 0.930 |
| hearth-demo | 12556008 | 24.242 | 1.654 |
| hearthd | 7836112 | 26.936 | 1.620 |
