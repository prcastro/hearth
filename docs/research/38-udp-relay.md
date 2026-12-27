# 38 — UDP voice relay on std.sys

## Recommendation

Use `std.sys` UDP (`std.sys.bind_udp`, `std.sys.Net.send_to` / `recv_from`) with `set_nonblocking` and `std.sys.Poll` (`epoll` on Linux, `kqueue` on macOS, `WSAPoll` on Windows) for the v1 voice relay. It compiles with zero deps, needs no FFI, allocates nothing per packet, and relays 50 peers x 50 packets/s (20 ms ticks, 160 B) over loopback with **zero drops** using **0.35–0.42 of one core** and **1.6 MB RSS**. On this machine fan-out costs ~3.2 us of kernel CPU per forwarded datagram (49 `sendto` per inbound packet), so one single-threaded core tops out near **6.5k inbound packets/s** all-to-all. Keep the relay behind a port so a later `sendmmsg`/multi-thread shard implementation can replace it; require a client jitter buffer of at least 60–100 ms.

## Exact package.blood

```blood
Package {
    name: "udp-relay"
    entry: "relay.main"
    caps: [.Net, .Stdio, .Clock, .Fs, .Env]
}
```

No deps, no grants. `.Fs` is only for the `/proc/self/stat` CPU probe; `.Env` for argv; `.Clock` for sleep; `.Stdio` for output; `.Net` covers sockets and `std.sys.Poll` (`.Process` is not needed once `main` lists services instead of `std.sys.Host`).

## Minimal working program (compiled and ran; full benchmark in /tmp/opencode/hearth-r/38/relay.blood)

```blood
namespace udpmin

pub fn main() -> u8 needs { std.sys.Net, std.sys.Poll, std.sys.Stdio } fails { std.sys.IoError } {
    let relay: std.os.Fd = std.sys.bind_udp(std.sys.SocketAddr.localhost(0u16))?
    defer std.sys.Net.close_quiet(move relay)
    std.sys.Net.set_nonblocking(relay, true)?
    let relay_port: u16 = std.sys.Net.local_port(relay)?
    let a: std.os.Fd = std.sys.bind_udp(std.sys.SocketAddr.localhost(0u16))?
    defer std.sys.Net.close_quiet(move a)
    let b: std.os.Fd = std.sys.bind_udp(std.sys.SocketAddr.localhost(0u16))?
    defer std.sys.Net.close_quiet(move b)
    std.sys.Net.set_nonblocking(b, true)?
    let b_addr: std.sys.SocketAddr = std.sys.SocketAddr.localhost(std.sys.Net.local_port(b)?)
    let p: std.sys.Poller = std.sys.Poll.open()?
    defer { std.sys.Poll.close(mut p) ?? () }
    std.sys.Poll.register(mut p, relay.borrow().raw_fd(), std.sys.Token { raw: 1u64 }, std.sys.Interest.of(.Readable))?
    let tx: std.bytes.Bytes = std.bytes.Bytes.new()
    tx.push_bytes(b"voice-packet")
    let _ = std.sys.Net.send_to(a, std.sys.SocketAddr.localhost(relay_port), tx.view_of())?
    let events: Vec<std.sys.PollEvent> = Vec.with_capacity<std.sys.PollEvent>(4u64)
    let rx: std.bytes.Bytes = std.bytes.Bytes.with_capacity(64u64)
    let n: u64 = std.sys.Poll.wait(mut p, mut events, Option.Some(1_000_000_000u64))?
    if n > 0u64 && events[0].token.raw == 1u64 && events[0].readable {
        rx.clear()
        let info: std.sys.DatagramInfo = std.sys.Net.recv_from(relay, mut rx, 64u64)?
        let _ = std.sys.Net.send_to(relay, b_addr, rx.view_of())?
        let _ = info
    }
    0
}
```

Run output: `forwarded 12 bytes from 127.0.0.1:55888`. Beyond the minimal program, the relay loop is: on relay readable, loop `rx.clear(); recv_from(relay, mut rx, 2048)` until `IoError.kind is std.sys.IoKind.WouldBlock`; learn `info.addr` in `Map<SocketAddr, u64>` + `Vec<SocketAddr>`; for each known peer except sender call `std.sys.Net.send_to(relay, addrs[j], rx.view_of())`. `recv_from` **appends** to `Bytes` (clear it first); non-blocking empty read maps to `IoKind.WouldBlock`; `SocketAddr` is `Eq + Hash + Copy`; `Fd` is linear (`Vec.new_linear` + `push_linear` + `Vec.drain_with(close_quiet)`, and `errdefer` before risky calls).

## API locations (Blood 0.0.25 source)

- `std/sys/net.blood:53` service `Net`; `:57` `socket`; `:127` `bind`; `:130` `send_to`; `:134` `recv_from`; `:1118` `bind_udp`; `:1136` `dial_udp`; `:636` `Net.Live`; `:941` / `:980` its `send_to` / `recv_from`; `:89` `set_nonblocking`.
- Lower level (no service, needs `std.os.Libc`): `std/os/net.blood:679` `socket_of`, `:1475` `bind`, `:1497` `send_to`, `:1540` `recv_from_into`, `:1585` `recv_from_slice`, `:2073` `fcntl_nonblocking`, `:645` `POLLIN`; `std/os/poll.blood:724` `poll_batch_fd`. The raw `sendto`/`recvfrom`/`poll` externs sit in the private `NetSys` (`std/os/net.blood:329`).
- `std/sys/poll.blood:522` service `Poll`; `:32` `Token`; `:166` `PollEvent`; `:837` `Poll.Live`; `:562` `register_fd`. No `sendmmsg`/`recvmmsg` is exposed anywhere in `std` (only a comment in `pkg/http/h3/endpoint.blood:710`).

## Measured (Linux arm64, 16 cores shared; load average 18–25 during trials = noisy)

Benchmark: one server process + one client process on loopback; 50 peer sockets, each sending one 160 B packet every 20 ms (tick loop) for 5 s; server forwards each packet to the other 49 peers. Two runs:

| metric | run 1 | run 2 |
|---|---|---|
| inbound / forwarded / dropped | 12,550 / 613,725 / 0 | same |
| client received (expected exact) | 613,725 / 0 lost | same |
| server CPU (user+sys, `/proc/self/stat` + `/usr/bin/time`) | 2.31 s (42% of one core; user 0.09, sys 2.22) | 1.94 s (35%; user 0.05, sys 1.89) |
| relay avg fan-out per inbound packet (49 `sendto`) | 286 us | 244 us |
| relay queue wait avg / max | 11.5 / 57.7 ms | 8.3 / 69.0 ms |
| end-to-end latency min / p50 / p95 / p99 / max | 0.12 / 7.7 / 37.0 / 46.5 / 58.4 ms | 0.14 / 6.0 / 29.7 / 48.3 / 73.5 ms |
| server peak RSS | 1.6 MB | 1.6 MB |

Client process CPU was 0.96–1.09 s, i.e. load generation is not free; server numbers above are its own process. Throughput: ~2,270 inbound pkt/s and ~111k `sendto`/s at ~35–42% of one core; ~3.2 us CPU per forwarded datagram. Latency is dominated by head-of-line queueing on synchronized 20 ms bursts: 50 packets/tick x ~250 us fan-out ≈ 12.5 ms of work per 20 ms tick, so packets later in the burst wait. The p95/p99 tails are inflated by preemption on the shared host (max single fan-out 13–17 ms); idle-hardware latency is **UNVERIFIED**.

Build/run (same package, caps above): cold `blood build` (fresh dir) 9.03 s elapsed (4.86 s in an earlier lower-load attempt), 8.90 s user, 0.34 s sys; incremental rebuild after editing one file 0.21 s; no-change rebuild 0.03 s; `blood check` + `blood lint` clean (0 findings). Release binary **433,000 bytes stripped** (ELF arm64 pie, dynamically linked); `--dev` 1,161,832 bytes unstripped.

## Risks

- Shared host: CPU and especially p50/p95 latency were measured with load average 18–25 on 16 cores; re-measure on idle hardware before setting latency SLOs. Only loopback, IPv4, one process per side tested.
- Single-threaded fan-out is O(peers) syscalls per packet and queueing is burst-sensitive; multi-core scaling needs room sharding (one owner thread per room) or a batched-send primitive not yet in `std`.
- `Map` is unseeded (`std.Map` HashDoS): packet-source addresses are attacker-controlled; production should use `std.SecureMap` or an array scan for small rooms.
- Not covered here: per-packet authentication/encryption, replay windows, NAT keepalive, TCP/TLS fallback, admission/rate limiting, IPv6, many rooms (all topics for 14/21).
