# Testing and verification harness (48)
Recommendation: use four layers with `blood test`: unit tests over `MemFs`/`Clock.Test`/`Env.Test`/`Stdio.Capture`; `pkg/verify` tape properties and `Model` exploration; `std.sim.NetEnv` (SimNet + virtual clock) for deterministic protocol tests; one real-socket E2E test binding `localhost:0` via `http.serve_on` + `fork`. Keep tests in sibling `*_tests.blood`, add `verify` under `test_deps`, grant `http` its caps. All 8 spike tests compiled and passed on Blood 0.0.25 arm64; templates below are from `/tmp/opencode/hearth-r/48/harness/{package.blood,main_tests.blood}`.
## package.blood (exact)
```blood
Package {
    name: "harness"
    version: "0.1.0"
    entry: "harness.main"
    caps: [.Clock, .Env, .Fs, .Net, .Process, .Random, .Scheduler, .Stdio]
    test_caps: [.Clock, .Env, .Fs, .Net, .Process, .Random, .Scheduler, .Stdio]
    deps: [Dep { name: "http", source: .Blood, caps: [.Clock, .Fs, .Net, .Process, .Random, .Scheduler] }]
    test_deps: [Dep { name: "verify", source: .Blood }]
    grants: [
        Grant { via: ["http", "schedule"], caps: [.Clock] }
        Grant { via: ["http", "tls"], caps: [.Fs] }
        Grant { via: ["http", "tls.io"], caps: [.Fs, .Net] }
    ]
}
```
Added via `blood pkg add verify --test`; `blood pkg add http --caps Clock,Fs,Net,Process,Random,Scheduler` prints those grants. Test batches/skip-builds: `docs/guide/packages.md:15-42`.
## Unit template (MemFs, Clock.Test; Env.Test/Stdio.Capture also verified)
```blood
test "unit" {
    provide { std.sys.MemFs } {
        std.sys.Fs.write("/a", std.bytes.of_str("hi"))?
        assert std.sys.Fs.read_text("/a")? == "hi"
    }
    provide { std.sys.Clock.Test } {
        std.sys.Clock.sleep(std.time.millis(5))
        assert std.sys.Clock.now() == 5_000_000u64
        std.sys.Clock.Test.advance(std.time.millis(10))
        assert std.sys.Clock.now() == 15_000_000u64
    }
}
```
Owned FS (`std.r#test.MemFs.new()`, `write`, `read_text`); `std.sys.Env.Test.set("K", "v")` + `std.sys.Env.var("K")`; `std.sys.Stdio.Capture.feed_text("hi\n")` + `read_in`/`stdout_text`.
## Property and model templates (`pkg/verify`)
```blood
test "property" {
    verify.property(.{ seed: 48u64, trials: 200u64, name: "normalize" }) { mut t =>
        let raw: str = t.ascii(32u64)
        let once: str = normalize(raw)
        once == normalize(once) && once == once.trim()
    }
}
```
Models (verified): implement `verify.Model<S, A>` (`init`, `actions`, `step`, optional `check` invariants) and `verify.Named<A>`, then `verify.spec<Q, u64, u64>(Q { cap: 4u64 }).explore(.{ name: "bounded_queue", deadlock: false })`; `try_explore` returns the `Proof` for `verify.breaks(mutant, proof, .{}).assert_caught()`. Seed/tape variants: `test "seeded" (seed: u64)` runs seeds 0..7 (`--seeds 3` runs 3); `test "tape" (seed: u64, mut t: std.Tape)` uses `t.draw<u64>()`, `t.ascii(16)`, runs in the VM, and accepts `--seed`, `--replay`, `--fuzz 20` (verified: 8 cases native, 8 VM, fuzz 20 cases).
## Integration template (SimNet on virtual time)
```blood
test "integration" {
    provide { std.sim.SimTapeStore, std.sim.SimClockStore, std.sim.SimNetStore, std.sim.NetEnv } {
        std.sim.Env.seed(48u64)
        std.sim.NetCtrl.set_faults(std.sim.NetFaults { base_delay_ns: 30_000_000u64 })
        let l: std.os.Fd = std.sys.Net.listen(std.sys.SocketAddr.localhost(0u16), std.sys.ListenOptions { backlog: 4 })?
        defer std.sys.Net.close_quiet(move l)
        let p: u16 = std.sys.Net.local_port(l)?
        let c: std.os.Fd = std.sys.Net.connect(std.sys.SocketAddr.localhost(p), .None)?
        defer std.sys.Net.close_quiet(move c)
        let s: std.os.Fd = std.sys.Net.accept(l)?
        defer std.sys.Net.close_quiet(move s)
        let out: Vec<u8> = std.bytes.of_str("ping")
        std.sys.Net.send(c, out.view_of())?
        assert std.sys.Net.readable(s)? == 0u64
        std.sim.Env.advance_ns(30_000_000u64)
        assert std.sys.Net.readable(s)? == 4u64
    }
}
```
`NetEnv = SimClock, SimNet, SimPoll`; ephemeral ports start at `std.sim.SIMNET_EPHEMERAL_BASE` (49152). Faults/partitions: `Env.set_net_faults`, `Env.partition_both`, `Env.heal_both`, `Env.step_partition`. Full `SimHost` adds `SimDisk`/`SimEnvStore`, `Env.disk_crash`, and `Env.replay_token`/`Env.replay_strict` for bit-exact replays.
## E2E template (real HTTP server on port 0)
```blood
priv layer PingApp: http.App {
    fn routes(mut b: http.RouterBuilder) fails { http.RouteConflict } { b.add(http.Method.Get, "/ping", 0u32)? }
    fn handle(mut _req: http.Request) -> http.Response { http.Response.ok("pong") }
}
test "e2e" {
    provide { std.sys.Net.Live, std.sys.Poll.Live, std.sys.Clock.Live, std.tasks.Tasks = std.tasks.PoolTasks, PingApp } {
        let l: std.os.Fd = std.sys.Net.listen(std.sys.SocketAddr.localhost(0u16), std.sys.ListenOptions { backlog: 8 })?
        defer std.sys.Net.close_quiet(move l)
        let port: u16 = std.sys.Net.local_port(l)?
        let done: std.sync.Atomic<bool> = std.sync.Atomic.new<bool>(false)
        let ok: std.sync.Atomic<u64> = std.sync.Atomic.new<u64>(0u64)
        scope {
            let client: std.tasks.Task<(), std.tasks.NoError> = fork {
                try {
                    let fd: std.os.Fd = std.sys.Net.connect(std.sys.SocketAddr.localhost(port), .None)?
                    defer std.sys.Net.close_quiet(move fd)
                    std.sys.Net.send(fd, "GET /ping HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n")?
                    let rx: std.bytes.Bytes = std.bytes.Bytes.new()
                    for _ in 0..64u64 {
                        let n: u64 = std.sys.Net.recv(fd, mut rx)?
                        if n == 0u64 { break }
                    }
                    let text: str = std.bytes.to_str(rx.view_of()) ?? ""
                    if text.starts_with("HTTP/1.1 200 OK") && text.contains("pong") {
                        let _ = ok.fetch_add(1u64, std.sync.Ordering.AcqRel)
                    }
                } catch { std.sys.IoError { .. } => () }
                std.sync.Atomic.store(done, true, std.sync.Ordering.Release)
            }
            defer { let _ = std.tasks.Task.join_ok<()>(move client) }
            http.serve_on(l, http.ServeOptions { tick_ms: .Some(2u64), drain_ms: 100u64 }, |_ms: u64| -> http.TickAction {
                if std.sync.Atomic.load(done, std.sync.Ordering.Acquire) { http.TickAction.Stop } else { http.TickAction.Continue }
            })?
        }
        assert ok.load(std.sync.Ordering.Acquire) == 1u64
    }
}
```
Gotchas: one statement per line (no `;` separator); `fork` closures returning `()` fail only via `try/catch` (type `Task<(), std.tasks.NoError>`); consume linear `Task` with `defer join_ok` and linear `Fd` with `defer close_quiet(move fd)`; `http.serve_on` leaves `l` to the caller. Zero-socket alternative: `http.call` / `pkg/http/app/testkit.blood`; `BoundServer.bind(ServerConfig { port: 0 })` at `pkg/http/server/server.blood:353`.
## Measured and evidence
Measured warm: 8 tests pass (`picked=8 executed=8`); `-k e2e` wall 2.72 s including checks; slowest test 3 ms; `blood build harness.main` 64,584 B (strip 64,576 B). Cold compile time UNVERIFIED (shared package cache untouched).
- `docs/guide/testing.md` / `blood guide testing`: layers, `@tag/@skip/@timeout/@target`, flags `--seed/--seeds/--fuzz/--replay/--dev/--release/--guard/--asan/--tsan/--slowest`, no match exits 2.
- `std/test/layers.blood:271,570,732,765` (`Stdio.Capture`, `Env.Test`, `Clock.Fixed`, `Clock.Test`; `advance/set_step/reset` `:796-815`); `std/test/memfs.blood:8-60,133` (`MemFs` owned API and layer).
- `std/sim/net.blood:14,2979` (`SIMNET_EPHEMERAL_BASE`, `NetEnv`); `std/sim/env.blood:571,590,664,682,688,720-740` (`SimHost`, `Env.seed`, `replay_token`, `advance_ns`, `set_net_faults`, partitions/disk).
- `pkg/verify/README.md`; `pkg/verify/pbt.blood:50,70`; `pkg/verify/model.blood:576,595,637`; `pkg/verify/space.blood:186,198` (`try_explore`/`explore`); `pkg/http/server/app_service.blood:866` (`serve_on`); `pkg/http/serve_cancel_tests.blood:67-104,106,148` (worked server/task pattern).
- `docs/guide/packages.md:15-42` (`test_caps`, `test_deps`, batches). Examples: `std/sim/net_tests.blood:107-160` (SimNet exchange), `pkg/verify/break_gate_tests.blood:13-49` (model + mutants).
## Risks
- `pkg/verify` + `std.sim` add compile surface; keep them in `test_deps` and a separate test batch so release builds stay small (UNVERIFIED here; only warm test timing measured).
- `http.App` E2E tests need `Clock,Fs,Net,Process,Random,Scheduler` caps/grants; isolate pure tests in their own package/batch for `caps: []` speed. SimNet covers only `std.sys.Net` ops; raw OS sockets/native fds bypass it, and real E2E must bind port 0 (never fixed ports) so parallel runs do not collide.
