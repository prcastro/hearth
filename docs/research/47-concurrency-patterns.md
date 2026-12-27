# 47 Concurrency patterns: Channel, Shared<Mutex>, PoolTasks, threads, signals

## Recommendation
- Model mutable subsystems as a single-writer actor: one dedicated OS thread owns state and loops on `Channel<T>`; producers hold only `Sink<T>` handles and never touch actor state.
- Use a bounded power-of-two channel capacity <= 4096 (e.g. 1024) for the actor inbox. `Channel.new(0)` is unbounded and avoids the lock-free ring path; bounded rings use the Vyukov fast path and give backpressure (`channel.blood:126,381`).
- Distribute one `Sink<T>` per worker. For threads use `anchor.share()`; for PoolTasks jobs put pre-made sinks in `Shared<Mutex<Vec<Sink<T>>>>` and `try_pop` one per job. Linear values must be consumed on every exit path.
- Use `Shared<Mutex<T>>` only for small shared counters/maps (`with_mutex` borrows without moving; `release_mutex_with` disposes linear payloads). It is not the main message path.
- Long-running services: `std.sys.Thread.spawn(move arg, Thread.Options {}, entry)` with `needs { Threads }`; the entry captures no locals and uses only stateless/shareable services. Use PoolTasks (`par_map`, `run_workers`) for parallel jobs, not resident services.
- Shutdown: open `Signals` in `main` before spawning any worker (Linux masks signals only on the opening thread; later threads inherit, `signals.blood:54-56`). Keep the linear watcher in the owner, wake on `Signals.wait(w, Some(timeout))`, close/drop all `Sink`s so `recv` returns `ChannelClosed`, join the actor, then `Signals.close`. Use `defer { Signals.close(move w) ?? () }`.
- `std.rt` raw channel helpers are not visible to user packages; move/share `Sink` handles instead. `Channel.release` needs `T: Discard`; linear payloads use `close_drain`.

## Exact working spike (`/tmp/opencode/hearth-r/47/min/`)
`package.blood` (no deps or grants; `.Clock` is harmless, `std.perf.now_ns` needs no cap):
```blood
Package {
    name: "conc47min"
    src: "src"
    entry: "conc47min.main"
    caps: [.Stdio, .Clock, .Process, .Scheduler]
}
```
`src/main.blood`:
```blood
namespace conc47min
priv fn actor(move inbox: std.sync.Channel<u64>) -> (u64, u64) {
    let n: u64 = 0
    let s: u64 = 0
    loop {
        let next: Option<u64> = try { Option<u64>.Some(inbox.recv()?) } catch { std.sync.ChannelClosed {} => Option.None }
        match next { Option.Some(v) => { n += 1; s += v; continue () }, Option.None => break () }
    }
    std.sync.Channel.release(move inbox)
    (n, s)
}
priv fn sink_pool(ch: std.sync.Channel<u64>, n: u64) -> std.sync.Shared<std.sync.Mutex<Vec<std.sync.Sink<u64>>>> {
    let v: Vec<std.sync.Sink<u64>> = Vec.new_linear<std.sync.Sink<u64>>()
    for _ in 0..n { v.push_linear(ch.sink()) }
    std.sync.Shared.new_mutex<Vec<std.sync.Sink<u64>>>(move v)
}
priv fn send_job(reg: std.sync.Shared<std.sync.Mutex<Vec<std.sync.Sink<u64>>>>, id: u64, count: u64) -> u64 {
    let maybe = reg.with_mutex { mut v: Vec<std.sync.Sink<u64>> => v.try_pop() }
    let sink = match maybe { Option.Some(s) => s, Option.None => return 0u64 }
    let base = id * count
    for k in 0..count { let _ = sink.send(base + k + 1u64) }
    std.sync.Sink.release<u64>(move sink)
    count
}
priv fn drop_reg(move reg: std.sync.Shared<std.sync.Mutex<Vec<std.sync.Sink<u64>>>>) {
    std.sync.Shared.release_mutex_with<Vec<std.sync.Sink<u64>>>(move reg) { move v => Vec.drain_with<std.sync.Sink<u64>>(move v) { move s => std.sync.Sink.release<u64>(move s) } }
}
priv fn run(move watch: std.sys.SignalWatcher) -> u8 needs { std.sys.Stdio, std.sys.Signals, std.sys.Process, std.sys.Threads, std.tasks.Tasks } {
    defer { std.sys.Signals.close(move watch) ?? () }
    let p: u64 = 4u64
    let per: u64 = 100_000u64
    let mper: u64 = 200_000u64
    let ids: Vec<u64> = [i for i in 0..p]
    let root = std.sync.Shared.new_mutex<u64>(0u64)
    let t0 = std.perf.now_ns()
    let _ = std.tasks.par_map(ids.view_of(), |id: u64| -> u64 { let _ = id; let mine = root.share(); for _ in 0..mper { mine.with_mutex { mut v => v += 1u64 } }; std.sync.Shared.release_mutex<u64>(move mine); mper })
    let dm = std.perf.now_ns() - t0
    let ops = p * mper
    let final = match std.sync.Shared.try_unwrap_mutex<u64>(move root) { Result.Ok(v) => v, Result.Err(e) => { std.sync.Shared.release_mutex<u64>(move e); 0u64 } }
    std.sys.Stdio.eprintln("mutex ops=$ops ns=$dm ops_s=${ops * 1_000_000_000u64 / dm} final_ok=${final == ops}")
    let ch = std.sync.Channel.new<u64>(1024u64)
    let reg = sink_pool(ch, p)
    let actor_t = match std.sys.Thread.spawn(move ch, std.sys.Thread.Options {}, actor) {
        Result.Ok(t) => t,
        Result.Err(e) => { let std.sys.Thread.SpawnError { arg, error: _ } = move e; std.sync.Channel.release<u64>(move arg); drop_reg(move reg); return 1u8 },
    }
    let t1 = std.perf.now_ns()
    let _ = std.tasks.par_map(ids.view_of(), |id: u64| -> u64 { send_job(reg, id, per) })
    drop_reg(move reg)
    let (n, s) = std.sys.Thread.join(move actor_t)
    let dt = std.perf.now_ns() - t1
    let total = p * per
    std.sys.Stdio.eprintln("actor msgs=$total ns=$dt msgs_s=${total * 1_000_000_000u64 / dt} count_ok=${n == total && s == total * (total + 1u64) / 2u64}")
    let ch2 = std.sync.Channel.new<u64>(1024u64)
    let reg2 = sink_pool(ch2, 1u64)
    let actor2 = match std.sys.Thread.spawn(move ch2, std.sys.Thread.Options {}, actor) {
        Result.Ok(t) => t,
        Result.Err(e) => { let std.sys.Thread.SpawnError { arg, error: _ } = move e; std.sync.Channel.release<u64>(move arg); drop_reg(move reg2); return 2u8 },
    }
    let ts = std.perf.now_ns()
    let killed = try { std.sys.Process.kill(std.sys.Process.pid().to_u64(), std.sys.Signal.number(std.sys.Signal.Term))?; true } catch { std.os.Errno { code: _ } => false }
    let got = try { std.sys.Signals.wait(watch, Option.Some(2_000_000_000u64))? } catch { std.sys.IoError { .. } => Option<std.sys.Signal>.None }
    let wake_ns = std.perf.now_ns() - ts
    let one: Vec<u64> = [0u64]
    let _ = std.tasks.par_map(one.view_of(), |id: u64| -> u64 { send_job(reg2, id, 10_000u64) })
    drop_reg(move reg2)
    let (sn, ss) = std.sys.Thread.join(move actor2)
    let good = killed && got == Option.Some(std.sys.Signal.Term) && sn == 10_000u64 && ss == 50_005_000u64
    std.sys.Stdio.eprintln("signal ok=$good wake_ns=$wake_ns")
    if good { 0u8 } else { 4u8 }
}
pub fn main() -> u8 needs { std.sys.Stdio, std.sys.Signals, std.sys.Process, std.sys.Threads } {
    let watch = try { std.sys.Signals.open([std.sys.Signal.Int, std.sys.Signal.Term])? } catch {
        std.sys.IoError { .. } => { std.sys.Stdio.eprintln("no signal watcher"); return 2u8 },
    }
    provide { std.tasks.PoolTasks } { run(move watch) }
}
```
Blank lines were removed only for this listing. `blood check` and `blood lint` pass (0 findings); `blood build --release` and `./min` exit 0 with all checks true.
Measured Linux arm64, 16 cores shared with load avg ~25: cold release build with fresh `XDG_CACHE_HOME` 3.42 s; warm no-op 0.021 s; binary 442,120 B (432 KiB) already stripped (`strip --strip-all` leaves size unchanged). 8 runs: `Shared<Mutex>` 800k increments median 20.2M ops/s (10.7-29.0M); PoolTasks-actors 400k msgs median 6.19M msgs/s (1.82-23.6M); SIGTERM wake median 10.9 us (9.1-11.4 us). Pinned to 4 cores (4 runs): 14.8M ops/s, 6.28M msgs/s, 10.2 us. Larger variant (`/tmp/opencode/hearth-r/47/src/main.blood`, same caps, 479,896 B, cold 3.90 s, warm 0.007 s): unbounded actor 4.17M msgs/s median, bounded 1024 9.12M, PoolTasks actor 3.89M, request/reply echo 489k round trips/s (~978k channel msgs/s).

## Evidence
- `std/sync/channel.blood:177-185` linear `Channel`/`Sink`/`Receiver`; `:126,381` ring cap 4096 and fast-path condition; `:2486,2508,2576,2587` send/recv/close_drain/release; stress tests `std/sync/channel_tests.blood:159,194`.
- `std/sync/shared.blood:121,132,216,227,277,322,333`; `std/sync/mutex.blood:74-76,611`; 8-thread stress `std/sync/shared_tests.blood:239`.
- `std/tasks.blood:1968-1970` `provide { PoolTasks }`; `:1989-1990` width/carrier_limit; `:2484-2494` `par_map` and its shareable-capture rule.
- `std/sys/thread.blood:4-13,41,103,126,192`; spawn/join stress with Shared/Sink args `std/sys/thread_tests.blood:515`.
- `std/sys/signals.blood:54-56,444,499-518,620`; live self-signal test `std/sys/signals_tests.blood:200-213`; `std/sys/host.blood:1136` includes `Signals.Live`.

## Risks
- Host was heavily oversubscribed (load ~25 on 16 cores); throughput spans 10x between runs, so use these as order-of-magnitude, and rerun on an idle host for capacity targets.
- Single-writer actor serializes all writes; shard by channel/guild before the inbox rate becomes the bottleneck (measure queue depth/backpressure).
- Unbounded cap 0 avoids blocking but loses the lock-free ring path and can grow without bound under a slow actor; prefer bounded 1024-4096 with `try_send` shedding/metrics.
- Linear cleanup is verbose and easy to leak on error paths (especially `Thread.SpawnError { arg }`); wrap spawn/channel setup in helpers and test failure paths.
- Darwin/Windows signal wake behavior and long-duration soak behavior were not tested here: UNVERIFIED.
