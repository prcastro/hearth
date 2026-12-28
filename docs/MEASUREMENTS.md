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

