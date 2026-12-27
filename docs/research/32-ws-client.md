# 32 — SPIKE: WebSocket client with pkg/http for a native GUI
## Recommendation

Use `pkg/http`'s existing `http.WsConn` (RFC 6455 client, `ws://` and `wss://`) behind our own
`wsclient` port, not a hand-rolled socket. Run one background `fork` task per connection on
`PoolTasks`; it owns the linear `WsConn` and moves data through two `std.sync.Channel`s
(commands in, events out). The GUI never touches the socket: it drains `Client.try_next()` on a
`Runner` timer (`sh.every("ws-poll", 16ms, .Poll)`) or on an eventfd via `sh.fd`, and sends with
non-blocking `try_send` into a bounded command channel. Reconnect with exponential backoff in the
worker; always `deinit` then join. Pass `allow_insecure: true` for plaintext `ws://` and
`allow_private_ips: true` for loopback/LAN; both default to `false`. Keep custom roots as PEM `str`
in `Config` so `Config` stays `Shareable` and can be borrowed into `fork { ... }` (moving linear
locals into a fork is refused by Blood 0.0.25).
## Exact package.blood (compiles and tests on Blood 0.0.25)
```blood
Package {
    name: "wsclient"
    version: "0.1.0"
    entry: "wsclient.main"
    deps: [
        Dep { name: "http", source: .Blood, caps: [.Clock, .Fs, .Net, .Process, .Random, .Scheduler] }
        Dep { name: "tls", source: .Blood, caps: [.Fs] }
        Dep { name: "tls.io", source: .Blood, caps: [.Fs, .Net] }
    ]
    grants: [Grant { via: ["http", "schedule"], caps: [.Clock] }]
}
```
## Key excerpt (full exact code: /tmp/opencode/hearth-r/32/wsclient/{main.blood,main_tests.blood})

Types: `Command { SendText(str), Close }`; `Event { Connected { tls: bool }, Text(str),
Binary(Vec<u8>), Disconnected { clean: bool, code: u16, reason: str }, ConnectFailed { message: str },
Reconnecting { in_ms: u64 }, Stopped }`; `Config { url, protocol: Option<str>,
extra_headers: [(str,str)], allow_insecure, allow_private_ips, connect_timeout_ms, read_poll_ms,
reconnect_min_ms, reconnect_max_ms, max_frame_bytes, max_message_bytes, trust_pem: Option<str> }`.
```blood
pub fn open() -> (Client, std.sync.Receiver<Command>, std.sync.Sink<Event>) {
    let commands = std.sync.Channel.new<Command>(128u64)
    let events = std.sync.Channel.unbounded<Event>()
    let commands_rx = clone_receiver<Command>(commands)
    let events_tx = std.sync.Channel.sink<Event>(events)
    (Client { commands, events }, commands_rx, events_tx)
}
pub fn run(cfg: Config, commands_rx: std.sync.Receiver<Command>, events_tx: std.sync.Sink<Event>)
    needs { std.sys.Net, std.sys.Poll, std.sys.Clock, std.sys.Random,
            std.sys.TlsRoots, http.HostLookup, std.tasks.Tasks } {
    run_loop(cfg, commands_rx, events_tx)
}
```
Caller (tested with real loopback threads under `PoolTasks`; works when callbacks capture `client`
while UI state stays `Copy`):
```blood
let pair = open()
let client: Client = pair.0
let commands_rx: std.sync.Receiver<Command> = pair.1
let events_tx: std.sync.Sink<Event> = pair.2
scope {
    let task = fork { run(cfg, commands_rx, events_tx) }
    // UI/update drains client.try_next(), sends client.send_text("hi")
    Client.deinit(move client)
    let _ = std.tasks.Task.join_ok(move task)
    release_worker(move commands_rx, move events_tx)
}
```
Dial + poll loop (non-obvious: a read-deadline timeout is a `WsConnError`, not `None`; treating it
as disconnect causes a reconnect storm every poll):

```blood
let dial_cfg = http.WsDialConfig {
    allow_insecure: cfg.allow_insecure, allow_private_ips: cfg.allow_private_ips,
    connect_timeout_ms: cfg.connect_timeout_ms,
    client: http.WsClientConfig { max_frame_bytes: cfg.max_frame_bytes,
                                  max_message_bytes: cfg.max_message_bytes },
}
// wss PEM: tls.TrustStore.from_pem(pem.view_of()) then
// http.WsConn.connect_with_roots(url, headers, protocol, dial_cfg, roots)
// default: http.WsConn.connect(url, headers, protocol, dial_cfg)
let dl: u64 = http.read_deadline(std.sys.Clock.now(), cfg.read_poll_ms)
let polled: PollOutcome = try {
    match conn.next_event(dl)? {
        Option.Some(ev) => PollOutcome.Event(ev),
        Option.None => PollOutcome.Closed,
    }
} catch {
    http.WsConnError.Transport(http.FetchError.Timeout {}) => PollOutcome.Timeout,
    err => { /* emit Disconnected */ PollOutcome.Timeout },
}
```
## API evidence (Blood 0.0.25 source, read-only)
- `pkg/http/client/ws_client.blood:133-144,192-210,569-700,1136-1271`: pure sans-I/O `WsClient`
  (handshake, masking, fragments, UTF-8, auto-Pong, close codes); defaults `max_frame_bytes: 1 MiB`,
  `max_message_bytes: 4 MiB`, `max_header_bytes: 16 KiB`.
- `pkg/http/client/ws_client.blood:1280-1290,1649-1670`: `WsDialConfig` defaults
  `allow_insecure: false`, `allow_private_ips: false`, `connect_timeout_ms: 10_000`; `ws://` fails
  `FetchError.Insecure`, private IPs fail `FetchError.PrivateAddress`.
- `pkg/http/client/ws_client.blood:1637-1701`: `WsConn.connect_with_roots(...)` and
  `WsConn.connect(...)` (system roots loaded only for `wss`).
- `pkg/http/client/ws_client.blood:1730-1766`: `next_event(deadline) -> Option<WsEvent> fails
  WsConnError`; `None` = closed, timeout = `FetchError.Timeout`; auto-reply flush >= 5 s (`:1440`).
- `pkg/http/client/ws_client.blood:1796-1812,1885-1947`: `send_text`/`send_binary`/`send_ping`
  flush and poison on failure; `close(close, timeout_ms)` and `abort()` consume linear conn.
- `pkg/http/ws_client_tests.blood:593-680`: loopback `ws://127.0.0.1` shape under `PoolTasks`.
- `pkg/http/README.md:4-6,204-212`: WebSocket handshakes use `std.crypto` even without TLS; Blood
  TLS/crypto are early pre-alpha and unaudited, not for production.
## Measured on this host (Blood 0.0.25, arm64 Linux)

- `blood test`: 4 passed (plain loopback EOF->reconnect->echo; wss self-signed P-256 trust store;
  fail-closed insecure/private refusal; callback capture with Copy UI state).
- `blood build -o wsclient_bin`: cold 8.49 s (fresh copy, empty `BLOOD_CACHE_DIR`, shared pkg
  cache); warm no-op 0.14 s; binary 1,490,464 bytes (1.42 MiB), already stripped (`strip` unchanged).
- `blood check`: ok. `blood lint`: only test-helper `silent_catch` warnings (no errors).
## Risks / limits

- pkg/http + pkg/tls are pre-alpha, unaudited, API-changing; wrap `WsConn` behind our port so an
  audited TLS library can replace it. No proxy, no compression (extensions refused), TLS 1.3 only.
- Single owner thread polls with `read_poll_ms` (20 ms default): send latency up to one interval.
  Use 5 ms or a wakeable socket/poller design for low latency.
- `events` is unbounded (GUI must drain); `commands` is bounded (128) and `try_send` can reject.
- Reconnect backoff has no jitter; `Command.Close` is only observed on connect/serve.
- GUI timer wake via `Runner`/`Shell.every` was type-checked only via callback capture; no native
  window was opened, so the UI wiring itself is UNVERIFIED.
