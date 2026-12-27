# 33: Raw std.sys Net + Poller server vs pkg/http hello world

**Recommendation:** build Hearth's gateway on `std.sys.Net` + `std.sys.Poll` + `std.sys.Waker`, not on `pkg/http` as the transport. It accepts, reads, writes, and wakes across threads with exact fd accounting. A 1000-idle-connection echo server is 82 lines, 383,824 B stripped (386,832 B before the final trim), and 8.3 s CPU (~3-5 s contended wall) cold; the `http.serve` hello world is 720,696 bytes (+333 KB, +86%) and 21.4 s CPU cold. Use `pkg/http` for an optional admin/API surface, not the realtime path.

## Exact working raw program (Blood 0.0.25, arm64, compiles and runs)

`package.blood` (no deps, no grants):
```
Package {
    name: "raw"
    src: "src"
    entry: "raw.main"
    caps: [.Net, .Scheduler, .Stdio]
}
```
`src/main.blood` (82 lines; `-o rawbin`, default release, already stripped):
```
namespace raw
fn say(s: str) needs { std.sys.Stdio } { std.sys.Stdio.write_out(std.bytes.of_str("$s\n")) ?? () }
priv fn wake_soon(move w: std.sys.Waker) -> u64 {
    let end: u64 = std.perf.now_ns() + 150_000_000u64
    while std.perf.now_ns() < end {}
    w.wake()
    std.sys.Waker.release(move w)
    1u64
}
fn run() -> u8 needs { std.sys.Net, std.sys.Poll, std.sys.Threads, std.sys.Stdio } fails { std.sys.IoError } {
    let l: std.os.Fd = std.sys.Net.listen(std.sys.SocketAddr.localhost(0u16), std.sys.ListenOptions { backlog: 1024 })?
    defer std.sys.Net.close_quiet(move l)
    std.sys.Net.set_nonblocking(l, true)?
    let port: u16 = std.sys.Net.local_port(l)?
    let poller: std.sys.Poller = std.sys.Poll.open()?
    defer { let _ = try { std.sys.Poll.close(mut poller)?; true } catch { std.sys.IoError { .. } => false } }
    std.sys.Poll.register_fd(mut poller, l.borrow(), std.sys.Token { raw: 0u64 }, std.sys.Interest.of(.Readable))?
    let waker: std.sys.Waker = poller.waker(std.sys.WAKE_TOKEN)?
    defer std.sys.Waker.release(move waker)
    let thread = match std.sys.Thread.spawn(waker.share(), std.sys.Thread.Options {}, wake_soon) {
        .Ok(t) => t,
        .Err(e) => {
            let std.sys.Thread.SpawnError { arg, .. } = e
            std.sys.Waker.release(move arg)
            return 1
        }
    }
    defer { let _ = std.sys.Thread.join(move thread) }
    say("listening $port")
    let fds: Vec<Option<std.os.Fd>> = Vec.new_linear<Option<std.os.Fd>>()
    defer {
        Vec.drain_with<Option<std.os.Fd>>(move fds) { move opt =>
            match move opt {
                .Some(fd) => std.sys.Net.close_quiet(move fd),
                .None => (),
            }
        }
    }
    let events: Vec<std.sys.PollEvent> = Vec.with_capacity(64)
    while true {
        let n: u64 = std.sys.Poll.wait(mut poller, mut events, .Some(5_000_000_000u64))?
        for k in 0..n {
            let tok: u64 = events[k].token.raw
            if tok == std.sys.WAKE_TOKEN.raw { say("woke"); continue }
            if tok == 0u64 {
                loop {
                    let acc: Option<std.os.Fd> = try {
                        Option.Some(std.sys.Net.accept_nonblocking(l)?)
                    } catch {
                        std.sys.IoError { .. } => Option.None,
                    }
                    let .Some(cfd) = move acc else { break }
                    std.sys.Net.set_nonblocking(cfd, false) ?? ()
                    let slot: u64 = fds.len_linear()
                    fds.push_linear(.Some(move cfd))
                    if fds[slot] is .Some(ref_fd) {
                        std.sys.Poll.register_fd(mut poller, ref_fd.borrow(), std.sys.Token { raw: slot + 1u64 }, std.sys.Interest.of(.Readable))?
                    }
                    say("accepted")
                }
                continue
            }
            let slot: u64 = tok - 1u64
            if slot >= fds.len_linear() || fds[slot] is .None { continue }
            let rx: std.bytes.Bytes = std.bytes.Bytes.new()
            let got: u64 = if fds[slot] is .Some(ref_fd) { std.sys.Net.recv(ref_fd, mut rx) ?? 0u64 } else { 0u64 }
            if got > 0u64 {
                if fds[slot] is .Some(ref_fd) { std.sys.Net.send(ref_fd, rx.view_of()) ?? () }
                continue
            }
            let prev = std.mem.replace<Option<std.os.Fd>>(mut fds[slot], .None)
            if move prev is .Some(cfd) {
                std.sys.Poll.deregister_fd(mut poller, cfd.borrow()) ?? ()
                std.sys.Net.close_quiet(move cfd)
            }
        }
    }
    0
}
pub fn main() -> u8 needs { std.sys.Net, std.sys.Poll, std.sys.Threads, std.sys.Stdio } {
    try { run()? } catch { std.sys.IoError { .. } => 1 }
}
```
## Comparison (`blood build` default release, private caches, contended 16-core arm64 host)
`http` hello world `package.blood`: `deps: [Dep { name: "http", source: .Blood, caps: [.Clock,.Fs,.Net,.Process,.Random,.Scheduler] }]`; `grants: [Grant { via: ["http","schedule"], caps: [.Clock] }, Grant { via: ["http","tls"], caps: [.Fs] }, Grant { via: ["http","tls.io"], caps: [.Fs,.Net] }]`; package `hello`, `src: "src"`, `entry: "hello.main"`. Its 13-line `src/main.blood` is an `http.App` layer (GET `/` -> `http.Response.text(200, "hello\n")`, `unmatched_response`, `http.serve(18033)?` under `provide { std.sys.Host, Hello }`); `curl /` returned 200 + `hello`.
| metric | raw Net+Poller | pkg/http hello |
|---|---|---|
| cold wall / user CPU / max RSS | 3.0-5.4 s / 8.3 s / 363 MB | 3.6-5.7 s / 21.4-22.0 s / 886 MB |
| warm relink after deleting output / warm no-op | 0.19-0.28 s / 0.02 s | 0.41-1.78 s / 0.04 s |
| stripped binary (`file` says stripped; `strip` no-op) | 387,792 B (compact 383,824 B) | 720,696 B |
## Runtime evidence (measured with `/proc`)
- 1000 idle loopback clients: fds 6 -> 1006 (exactly +1000; 6 = listener, epoll fd, eventfd, stdio 0/1/2); 1005 after one close, 1002 after three more, 6 after all. Accepting 1000 took 0.029 s client-side.
- VmRSS 1808 KB idle -> 1864 KB with 1000 idle (+56 KB user space, ~56 B/conn); kernel socket buffers excluded (UNVERIFIED real cost).
- Cross-thread wake: `Thread` holding `waker.share()` busy-waits 150 ms then `waker.wake()`; `Poll.wait(..., Some(5s))` returned with `WAKE_TOKEN` 0.150 s after "listening" (5 s timeout did not fire); deferred `Thread.join` clean.
- Echo `sendall(b"ok")` on idle connection 500 returned `b"ok"`; accept, read, write, close, deregister all work. Accepted sockets inherit nonblocking, so the spike flips them blocking; real server needs `send_from` loop + Writable + backpressure.
## Gotchas and source evidence
- `Token`/`PollEvent` fields unmarked = public for now (`std/sys/poll.blood:32-38`); one `Poller.waker(token)` attaches one eventfd sharing same token, different token fails `Exists` (`poll.blood:582-603`); `Waker.wake` zero-alloc 1-bit coalesced (`poll.blood:674-680`); `Poll.wait` refills caller `Vec` (`poll.blood:522-550`); Linux live backend epoll/epoll_pwait2 (`poll.blood:9-20`).
- `Waker` is linear/shareable (`.share()`, `release(move w)`); `Thread.spawn` failure returns `SpawnError { arg, error }` whose `arg` must be released (`std/sys/thread.blood:95-105,126-180`). `Fd` is linear (`std/os.blood:141`): store in `Vec<Option<Fd>>`, drain via `Vec.drain_with` in a `defer` (`std/vec.blood:163`); no `?` before the accepted fd is moved into storage.
## Risks
- Spike only: no connection cap, write backpressure, idle timeout, framing, or TLS; blocking echo per connection stalls the loop on a slow peer.
- ~56 B/conn is user space only; kernel socket memory dominates at scale; benchmark 10k+ with `ss -m` before sizing.
- Build wall times noisy on the shared host; user CPU and binary sizes reproduce. `pkg/http` costs +333 KB (+86%) and ~2.6x compile CPU.
