# 31 SPIKE: WebSocket server with pkg/http

## Recommendation
- Build WebSocket handshakes as an `http.Exchange` layer returning `http.Outcome.Upgrade` with a `ResponseHead` carrying `Connection: Upgrade`, `Upgrade: websocket` and `Sec-WebSocket-Accept: http.websocket_accept_key(key)`. Run it with `http.BoundServer.run` (Linux `io_uring` when eligible, else `Poll`). Do not use `App`, SSE, or `StreamApp` for WS: only `Exchange.on_upgrade` hands over the socket with the buffered tail bytes intact.
- In `on_upgrade`, wrap `http.Duplex.from_detached(detached)` and move it through a bounded `std.sync.Channel<HubCmd>` to one single-writer hub task holding a `std.sys.Poller`; wake it with a `std.sys.Waker` (`poller.waker(WAKE_TOKEN)`). The HTTP reactor never drives the upgraded socket after handoff.
- A connection pushes to another by broadcasting in the hub: `http.ws_encode_frame` once, then append to each peer's bounded `tx` queue and flush non-blocking. Drop/close peers whose unsent queue exceeds the cap (`TX_CAP`, 64 KiB here) instead of growing memory.
- Immediately call your `read_slot` after registering a newly attached `Duplex`: `Duplex.from_detached` can already hold pipelined frame bytes, and poll readiness will not fire for bytes already buffered. This was the only bug in the first run.
- Loop `http.ws_decode_frame` yourself: reject unmasked client frames, count/validate frame limits, answer PING with PONG, echo CLOSE then close, and reassemble fragments/UTF-8 across fragments yourself (the helper checks one frame only).
- TLS `wss://` is not available through `Exchange` in 0.0.25: `Outcome.Upgrade` answers `501` when `session.is_tls` (`pkg/http/server/exchange.blood:777-783`); `BoundServer.run_tls` does the same (`pkg/http/server/server.blood:953-956`). Terminate TLS at a reverse proxy/own TCP terminator for v1.

## Evidence (read-only Blood 0.0.25 source under /tmp/opencode/blood-src-0.0.25)
- `pkg/http/server/exchange.blood:157-181` defines `Outcome.{Pull,Sse,Upgrade}`; `:221-229` documents `on_upgrade`, including that the reactor never reads/writes the detached socket again and `Option.Some` declines it for transport close; `:944-950` invokes it from delivered `DetachedConn`s; `:777-795` serializes the `101` and rejects TLS with `501`; `:2041-2062` has `serve_exchange*`.
- `pkg/http/server/duplex.blood:1-20,99-115,218-312,346-362`: linear `Duplex` wraps an owned non-blocking fd plus preserved unread bytes (`from_detached`, `from_fd`, `from_tls`), non-blocking `read`/`write` returning `Moved|Blocked|Ended|Failed`, `shutdown_write`, `into_fd`, `close`; `needs_recv` warns poll readiness is insufficient for TLS-decrypted/buffered data.
- `pkg/http/websocket.blood:1-4,44-57,113-144,151-221`: handshake key derivation is zero-heap; frame encode/decode is RFC 6455 with minimal-length checks, control-frame limits, close-code/UTF-8 checks, `TooLarge`/`Malformed`; caller still checks masking, fragment order/size, and UTF-8 across fragments (`:146-150`). There is no server loop or socket code in this file.
- `pkg/http/server/server.blood:743-813,919-923`: `BoundServer.run` → `bound_server_session_loop`; on Linux + TCP + inactive `PipeLane` + native fd + system poller it runs `serve_exchange_uring_core`, else falls back to `Poll` `Reactor` (`:759-778`). `pkg/http/server/reactor_stream.blood:842-909,1041-1046` exposes `push_sse`/`close_stream` for SSE streams only; there is no push API for an upgraded fd. `pkg/http/server/app_service.blood:54-66,693-700` is the separate `StreamApp` path (manual `Reactor.dispatch_stream_service`, not `http.serve`).
- `pkg/http/h1/response.blood:328-343` has `http.write_websocket_upgrade` for raw-tx/`StreamApp`; the `Exchange` path builds the same head through `ResponseHead.with_header`. Tests confirm upgrade delivery with trailing bytes over `Poll` and `io_uring`: `pkg/http/exchange_tests.blood:330-334`, `pkg/http/uring_exchange_tests.blood:1502-1516`. `pkg/http/server_tests.blood:631-654` confirms TLS `BoundServer.run_tls` answers `501` to Upgrade.
- `pkg/http/websocket.blood` + `bench/concurrency-arena/src/ws_arena.blood:239-275` show the fallback pattern: the benchmark multiplexes raw sockets and polls itself (no `http.Exchange` server), using only `websocket_accept_key`, `ws_encode_frame_into`, `ws_decode_frame`; that costs hand-rolled HTTP parsing and does not show `pkg/http`'s reactor serving HTTP.
- `pkg/http/README.md:3-6,183,206,212`: TLS/crypto are unaudited pre-alpha; Exchange supports tests with `http.Call.Loopback` only for normal App routing; TLS is not a WS transport here.
- Verified on this host with `strace -f -e trace=io_uring_setup ./final-bin`: `io_uring_setup(512, ...) = 7`, so the bound server really used the `io_uring` path, not the `Poll` fallback.

## Measured (Linux arm64, 16 cores shared by 50 agents; noisy)
| metric | value |
|---|---|
| cold release build, fresh `--db`, `BLOOD_OBJ_CACHE=0` | 5.76 s |
| warm no-op release build (same store) | 0.06-0.39 s |
| default `blood build` warm no-change | 0.39 s |
| stripped binary (`file`: ELF aarch64, stripped) | 1,193,472 B (1.14 MiB) |
| binary run time, loopback suite | ~0.01-0.02 s |
| suite result | `PASS attaches=3 broadcasts=703 pongs=3 overflows=1 malformed=0 checks=9` |

Binary includes `pkg/http` (HTTP/1.1 + TLS/HPACK parsing linked through `http`), `std.tasks.PoolTasks`, and the test clients; `strip -s` did not change size because Blood output was already stripped.

## Risks
- `Outcome.Upgrade` + `Duplex` is low-level: WebSocket handshake validation (method, version 13, `Connection` token, key), masking, fragmentation, UTF-8 across fragments, close codes, ping flood and idle timeouts are ours to enforce; the spike rejects malformed/unmasked frames and closes on overflow, but has no ping timeout or fragment reassembly (UNVERIFIED).
- One single-writer hub thread serializes framing and fan-out; for many channels shard hubs by channel/guild, and remember every `Duplex` must be moved out/in for read/write (linear ownership makes helper code verbose; use a `Vec<Option<Duplex>>` plus `std.mem.replace`).
- Backpressure threshold was verified only on loopback with a non-reading client; TCP send-buffer size and scheduling change when overflow occurs. Production needs per-peer byte cap, write deadline/stall timeout, and metrics (not implemented here; UNVERIFIED).
- TLS termination at a proxy is the only working `wss` path shown; proxy must forward `Upgrade`/`Connection` and not buffer frames. Native TLS WS (`Duplex.from_tls`) is untested here and requires a different Exchange transport (UNVERIFIED).
- The hub uses a 2 ms poll timeout plus `Waker`; do not use `StreamApp.on_upgrade_detach` with `http.serve` (it is not wired), and do not expect `push_sse` to reach upgraded sockets.

## Exact working code (verified: `blood check` ok, `blood lint` 0 findings, program prints PASS)
Full source is `/tmp/opencode/hearth-r/31/ws-spike/main.blood` (788 lines, no comments); `package.blood`:
```blood
Package {
    name: "ws_spike"
    version: "0.1.0"
    entry: "ws_spike.main"
    caps: [.Clock, .Env, .Fs, .Net, .Process, .Random, .Scheduler, .Stdio, .Tty]
    deps: [
        Dep { name: "http", source: .Blood, caps: [.Clock, .Fs, .Net, .Process, .Random, .Scheduler] }
    ]
    grants: [
        Grant { via: ["http", "schedule"], caps: [.Clock] }
        Grant { via: ["http", "tls"], caps: [.Fs] }
        Grant { via: ["http", "tls.io"], caps: [.Fs, .Net] }
    ]
}
```
`package.lock` resolves `http` and siblings at commit `427981f4d5a53da52eaa1f70b75170bd23c2de46` (tag `v0.0.25`). Core of the exact `main.blood`:
```blood
namespace ws_spike

priv const ROUTE_WS: u32 = 1u32
priv const MAX_FRAME: u64 = 1_048_576u64
priv const TX_CAP: u64 = 65_536u64

priv enum HubCmd {
    Attach { id: u64, conn: http.Duplex },
}

priv fn dispose_cmd(move cmd: HubCmd) needs { std.sys.Net } {
    match move cmd {
        HubCmd.Attach { id: _, conn } => http.Duplex.close(move conn),
    }
}

priv layer WsExchange(move to_hub: std.sync.Sink<HubCmd>, move wake: std.sys.Waker): http.Exchange needs { std.sys.Net } {
    defer release_hub_sink(move to_hub)
    defer release_waker(move wake)

    fn routes(mut b: http.RouterBuilder) fails { http.RouteConflict } {
        b.add(http.Method.Get, "/ws", ROUTE_WS)?
    }

    fn handle(_meta: http.RequestMeta, mut req: http.Request, _body: http.CompletedBody) -> http.Outcome {
        let key: str = req.header("Sec-WebSocket-Key") ?? ""
        let version: str = req.header("Sec-WebSocket-Version") ?? ""
        let accept: str = http.websocket_accept_key(key)
        if version != "13" || accept.len == 0u64 {
            return http.Outcome.Reply(http.Response.text(400u16, "bad ws request\n"))
        }
        let head_res: Result<http.ResponseHead, http.InvalidHeader> = try {
            let h0: http.ResponseHead = http.ResponseHead.new(101u16)
            let h1 = h0.with_header("Connection", "Upgrade")?
            let h2 = h1.with_header("Upgrade", "websocket")?
            h2.with_header("Sec-WebSocket-Accept", accept)?
        }
        match move head_res {
            .Ok(head) => http.Outcome.Upgrade { head: move head },
            .Err(_) => http.Outcome.Reply(http.Response.text(500u16, "head\n")),
        }
    }

    fn on_upgrade(meta: http.RequestMeta, _flight: http.FlightId, move detached: http.DetachedConn) -> Option<http.DetachedConn> {
        let conn: http.Duplex = http.Duplex.from_detached(move detached)
        let cmd: HubCmd = HubCmd.Attach { id: meta.conn_id.raw(), conn: move conn }
        match to_hub.try_send(move cmd) {
            .Ok(()) => wake.wake(),
            .Err(err) => match move err {
                .Full { item } => dispose_cmd(move item),
                .Closed { item } => dispose_cmd(move item),
            },
        }
        Option.None
    }
}

```
The hub loop (`main.blood:354-420`) drains `Channel.try_recv`, registers each fd on `std.sys.Poll`, calls `read_slot` immediately after attach to consume `Duplex` buffered bytes, handles PING/PONG/CLOSE/TEXT/BINARY in `handle_frame` (`:212-270`), and closes all owned `Duplex`es and `Poller` on exit. The loopback suite in `client_run` (`:623-700`) performs 3 upgrades (one with a pipelined masked frame), broadcasts, ping/pong, close handshake, and a 700×16 KiB slow-client flood proving overflow disconnect; `run()` (`:702-781`) wires `BoundServer.bind` in a forked server task, hub in the main thread, and a short `Ticker` stop flag.
