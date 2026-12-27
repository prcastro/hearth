# 49 Compile time and binary size
## Recommendation

- Split Hearth into a workspace of small packages. Ten packages vs one measured the same warm
  build (0.11-0.17 s), incremental edit (0.17 s) and binary (105,336 B); cold build paid only
  ~0.2-0.3 s for loading 10 members. An unused `http` dep adds no binary size (85,440 B).
- Build the server with `--release` (default `-O3`, already stripped). For release artifacts add
  `--opt z --strip-blame`: hello is 54,512 B vs 85,504 B default and 891,048 B with `--symbols`.
  Do not ship `--dev` (237,080 B) or `--symbols`.
- Keep `pkg/ui` in the client binary only, never in the server. Server with `pkg/http` API/serve:
  807,784 B, cold 6.41 s, warm 0.73 s; `pkg/http` client: 1,600,600 B, cold 7.45 s, warm 0.31 s;
  `pkg/sql` used: 134,176 B, cold 2.27 s, warm 0.10 s; minimal `pkg/ui` app: 999,336 B, cold
  6.58 s, warm 0.59 s plus dynamic Wayland/X11/wgpu/font libraries.
- Budget `@derive`: one `@derive(std.Json)` type adds ~36 KB and ~0.3 s cold to a tiny program
  (std.json runtime); each extra JSON struct adds ~520 B and ~9 ms cold. Prefer `bind.Pack` for
  internal events: 20 packed structs were 125,296 B vs 150,088 B for 20 JSON structs.
- Do not use glibc static linking for normal releases: a `BLOOD_CC` wrapper adding `-static`
  produced a working 620,080 B binary vs 85,504 B dynamic (~7.3x). The musl target is the clean
  static route but fails here without `musl-dev`/`BLOOD_MUSL_SYSROOT`.
- `blood daemon` only routes `--dev` builds and `check`; release builds are deliberately skipped.
  It saved ~25-30% on dev rebuilds after edits (0.14 vs 0.19 s; 0.47 vs 0.67 s on the HTTP app) but
  RSS grew 6 -> 184 MB after 11 tiny requests and 432 MB on the HTTP app. Do not require it in CI
  or on build machines; treat it as an opt-in local cache with a low `BLOOD_DAEMON_MAX_MB`.

## Exact working code and manifests

`package.blood` and `main.blood` for the minimal std-only program:
```blood
Package { name: "app", entry: "app.main" }
```
```blood
namespace app

pub fn main() needs { std.sys.Stdio } fails { std.sys.IoError } {
    std.sys.Stdio.write_out("hello from app\n")?
}
```
Local deps were copied from `/tmp/opencode/blood-src-0.0.25/pkg` (symlinks refused:
`pkg/sql: is a symbolic link, and a package path is a real directory inside the checkout`):
```blood
Workspace { members: ["app", "pkg/sql"] }
```
```blood
Package { name: "app", entry: "app.main", deps: [Dep { name: "sql", caps: [.Clock] }] }
```
```blood
Workspace {
    members: ["app", "pkg/http", "pkg/html", "pkg/schedule", "pkg/tls", "pkg/tls/io"]
    grants: [Grant { via: ["http", "tls"], caps: [.Fs] }, Grant { via: ["http", "tls.io"], caps: [.Fs, .Net] }]
}
```
```blood
Package { name: "app", entry: "app.main", deps: [Dep { name: "http", caps: [.Clock, .Fs, .Net, .Process, .Random, .Scheduler] }] }
```
```blood
Workspace { members: ["app", "pkg/ui", "pkg/ui/app", "pkg/ui/authority", "pkg/ui/doc", "pkg/ui/handoff", "pkg/ui/render_plan", "pkg/ui/tokens", "pkg/abi", "pkg/color", "pkg/gpu", "pkg/motion"] }
```
```blood
Package { name: "app", entry: "app.main", deps: [Dep { name: "ui", allow_ffi: true }, Dep { name: "ui.app", allow_ffi: true }] }
```
For a local `ui` member, `allow_callbacks` is refused: `error: ... 5:9: 'allow_callbacks'
wants callbacks approved only on an external (.Blood or .Git) dependency that is also granted
allow_ffi: true`; dropping it compiled. Keep it only for an external `ui` dep.

## Measurements (Linux arm64, shared 16-core machine; min of 3-5 runs)

Fresh `BLOOD_CACHE_DIR` makes the first build populate ~81 MB and costs ~1.3 s; warm builds reuse it.
| Case | cold s | warm s | binary B |
|---|---:|---:|---:|
| hello, `--release` | 1.27 | 0.09 | 85,504 |
| hello, `--dev` | 0.61 | 0.09 | 237,080 |
| 10 modules, 1 package | 1.30 | 0.13 | 105,336 |
| workspace, 1 app package | 1.27 | 0.11 | 105,336 |
| workspace, app + 10 library packages | 1.54 | 0.15 | 105,336 |
| workspace, app + 20 unused packages (100 files) | 1.43 | 0.10 | 105,336 |
| `pkg/sql` query used | 2.27 | 0.10 | 134,176 |
| `pkg/http` client used | 7.45 | 0.31 | 1,600,600 |
| `pkg/http` `@derive(http.Api)` + `http.serve` | 6.41 | 0.73 | 807,784 |
| `pkg/ui` + `ui.app` example | 6.58 | 0.59 | 999,336 |
| 1 struct, no derive | 1.22 | 0.10 | 103,968 |
| 1 JSON-derived struct | 1.54 | 0.10 | 140,232 |
| 20 JSON-derived structs, encoded | 1.71 | 0.12 | 150,088 |
| 20 Pack-derived structs, packed | 1.55 | 0.11 | 125,296 |

Hello sizes: default 85,504; `--opt s` 61,080; `--opt z` 59,544; `--strip-blame` 80,776;
`--opt z --strip-blame` 54,512; `--lto thin` 89,744; `--symbols` 891,048 (`strip -s` -> 92,432);
`--dev` 237,080 (`strip -s` -> 162,624). Static wrapper via `BLOOD_CC`, adding `-static` only when
no `-c/-E/-S` argument: 620,080 B, `ldd` says not a dynamic executable, and it ran. `--strip-blame`
is a hidden release-only flag. `--lto thin` worked despite no `ld.lld` symlink. musl target error:
`missing musl CRT or static libc ... install musl-dev (Debian/Ubuntu) or set BLOOD_MUSL_SYSROOT`.

Daemon: release warm direct 0.09 s vs `BLOOD_DAEMON=1` 0.10-0.12 s with `requests=0`; dev warm
direct 0.09 s vs daemon 0.11-0.12 s; edit rebuild direct 0.19 s vs daemon 0.14 s; HTTP app dev warm
direct 0.67 s vs daemon 0.47 s. `blood check` warm was 0.00-0.01 s for 1/10/20 packages, cold
0.41-0.55 s.

## Evidence

- `--dev` is `-O0`, `--release` is `-O3` and default: `docs/guide/testing.md:43`,
  `docs/compiler-workflow.md:75`; `--symbols` keeps source lines/locals/struct fields:
  `docs/compiler-workflow.md:79`.
- `--strip-blame` hidden and release-only; cannot combine with `--symbols` or `--dev`:
  `compiler/drive/cli_parse.blood:87`, `compiler/drive/cli_parse.blood:573-582`; release strips
  debug printing from `std.dbg`: `compiler/emit/shard/plan.blood:574-594`.
- Daemon routes only `Check` and dev `Build`; release/IR/PGO stay in process:
  `compiler/drive/daemon/wire.blood:399-411` (release exclusion line 410).
- Package costs: `pkg/http/package.blood:10-15`, `pkg/sql/package.blood:1-10`,
  `pkg/ui/package.blood:33-48`, `pkg/ui/app/package.blood:6-9`;
  JSON/Pack derivers `std/json.blood:256`, `std/bind/pack.blood:134`;
  musl requirement `docs/targets.md:15-16`.

## Risks

- Numbers are from this shared arm64 machine; repeat on x86-64 and CI runners. The 1.27-1.54 s cold
  range is noisy and partly dominated by populating the 81 MB cache, not code size.
- UNVERIFIED: combined server (`http` + `sql.sqlite`/`bsqlite` + crypto/auth) binary size and cold
  time; static musl build size; Windows/macOS sizes; daemon memory growth over hours.
- `--opt z` slows runtime; benchmark hot paths before using it beyond size-sensitive releases.
- `pkg/ui` links optional system libraries dynamically (`libwayland-client`, `libxcb`,
  `libharfbuzz`, `libfreetype`, ...); a portable "small binary" client still needs those packaged.
