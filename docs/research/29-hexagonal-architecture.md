# 29 — Hexagonal architecture and deterministic simulation testing

## Recommendation

Use ports and adapters only where an external system or a test seam exists, and split the server into a pure domain/decider core, a thin effectful application shell, and adapters wired in one composition root. In Blood, ports are `service` declarations and adapters are `layer`s; the compiler's `needs`/`provide` effect system enforces the dependency direction without interfaces, vtables, or dynamic dispatch.

Recommended packages (few, one-way dependencies):
- `hearth.domain`: IDs, commands, events, state, and pure decision functions (`decide(cmd, state) -> [Event] | Reject`, `evolve(state, event) -> state`), plus permission evaluation and validation. No `needs`, no clock, no RNG, no I/O; timestamps, IDs, and sequence numbers arrive inside the input struct.
- `hearth.app`: command/event core and its single-writer runtime: load state, decide, append events in one transaction, evolve, emit effects. Declares the ports it needs; contains no adapter code.
- `hearth.ports`: `service` declarations for server-side capabilities: `EventLog`, `ReadModel`, `BlobStore`, `Clock`, `IdMint`, `Random`, `Outbound` (fan-out), later `Search`. One port per external capability, not per table. Write-side ports append event batches; read-side ports expose purpose-built queries (timeline page, unread count), not a generic repository.
- Adapters: `hearth.store.sqlite` / `.pg` (implement `EventLog`, `ReadModel`, `BlobStore`), `hearth.gateway.ws` (inbound frames and `Outbound`), `hearth.voice`, `hearth.bots`, `hearth.media`. Adapter types never appear in core signatures; wire DTOs map to domain events at the edge.
- Composition roots: `server.main` and `client.main` call `provide { ... }`; config chooses runtime values, never dynamically loads adapters. UI client reuses `hearth.domain`/shared wire codec but has its own ports (`Transport`, `Media`, `LocalStore`).

Core rules that make this fast:
- One single-writer actor per channel (or small shard) owns mutable channel state and processes commands sequentially; parse/decode, disk reads, blob work, and fan-out run concurrently outside it. This gives per-channel ordering with no locks.
- Keep the hot path synchronous and pure: prefetch everything `decide` could need (permissions, membership, recent edits) in the shell before calling it, like TigerBeetle's prefetch-then-synchronous-commit split. Prefer batch-draining the command queue into one event batch and one transaction/fsync.
- Event log is the source of truth; read models are projections. Rebuild actor state by replaying/snapshotting events. Do not route voice/media packets through the event log; they stay in the imperative shell.
- Put time, randomness, and ID generation behind ports and pass results into commands; blood's effect system already makes pure code unable to reach the host clock/FS by accident.

Deterministic simulation testing (DST), staged:
1. Always make the whole server a state machine over injected ports. Blood's `std.sim.SimHost` bundle already provides a deterministic environment driven by one `std.Tape` and virtual clock (`SimClock`, `SimRandom`, `SimFs`, `SimNet`, `SimPoll`; `std/sim/env.blood:1-7`, `std/sim/net.blood:1-5`). Simulate the core in one thread with in-memory `EventLog`/`ReadModel` layers, a seeded command/fault generator, and invariant checks after every event (per-channel sequence gapless and monotonic, state equals folded events, no permission escalation, idempotent resend).
2. Add faults: drop/duplicate/reorder/delay client frames, fail storage before/after commit, crash by discarding actor state and replaying the log, jump/skew the clock. Use `blood test --seed/--seeds/--replay` to reproduce a seed; print it on every failure.
3. Later, run multiple logical nodes in one process over `SimNet` and add partitions; only after the real adapters exist, keep integration tests against real SQLite and loopback sockets. Do not attempt a full TigerBeetle-grade whole-system DST for v1.

## Evidence

- Cockburn, Hexagonal Architecture (2005): ports/adapters let the application run without a real database and be regression-tested, with technology-specific adapters converting external events into calls/messages: https://alistaircockburn.com/Articles/Hexagonal-Architecture and archived original http://alistair.cockburn.us/hexagonal-architecture.
- Bernhardt, Boundaries (2012) and Functional Core, Imperative Shell: decisions are pure functions over plain values; the shell reads inputs, calls the core, and performs effects; the core never calls the shell: https://www.destroyallsoftware.com/talks/boundaries and https://functional-architecture.org/functional_core_imperative_shell.
- Chassaing's Decider pattern: `decide(cmd, state) -> events`, `evolve(state, event) -> state`, with clock/DB outside and passed in as input: https://thinkbeforecoding.com/post/2021/12/17/functional-event-sourcing-decider and https://www.eventfoundation.io/concepts/deciders.
- TigerBeetle VOPR: clock, network, and disk are stubbed; a seed plus commit replays any failure exactly; simulated time runs arbitrarily faster; heavy assertions and state checkers stay on: https://github.com/tigerbeetle/tigerbeetle/blob/main/docs/internals/vopr.md.
- TigerBeetle architecture: single thread simplifies the model and testing; synchronous `commit` does no I/O while all I/O happens in a separate prefetch phase; control-plane branching is kept out of data-plane loops; the message bus contract assumes drop, duplication, reordering, and corruption; determinism "supercharges randomized testing": https://github.com/tigerbeetle/tigerbeetle/blob/main/docs/ARCHITECTURE.md.
- FoundationDB Simulation: deterministic single-threaded simulation of a whole cluster under Flow, virtual time (about 10:1 simulated-to-real), fault injection at network/machine/datacenter level, trillions of simulated CPU-hours: https://apple.github.io/foundationdb/testing.html.
- TigerBeetle on why static limits and no runtime allocation bound everything: https://github.com/tigerbeetle/tigerbeetle/blob/main/docs/ARCHITECTURE.md (Static Memory Allocation). Useful as a direction for hot buffers; not a v1 requirement.

Blood mapping (read from the 0.0.25 source):
- Services are open interfaces and any package can write a layer; roots wire with `provide` (`blood guide effects`). `std.sys.Clock` is a service with a live layer (`std/sys.blood:8`, `std/sys.blood:88`); tests swap in `Clock.Fixed` and `Clock.Test` layers (`std/test/layers.blood:732`, `std/test/layers.blood:765`).
- `MemFs` is an in-memory `std.sys.Fs` for tests (`std/test/memfs.blood:1-13`).
- `std.sim.SimHost` composes `SimClock`, `SimRandom`, `SimFs`, `SimNet`, `SimPoll` over one `std.Tape`; `SimNet` injects short reads/writes, EAGAIN, delayed chunks, reset/EPIPE, drops, and partitions (`std/sim/env.blood:1-7`, `std/sim/net.blood:1-5`).
- Closure fields cannot be stored (`blood` skill traps), which reinforces services-as-layers over callback injection. UNVERIFIED whether generic services or deeply stacked layers compile cleanly and cheaply; measure before relying on them.

## Risks

- Blood is pre-alpha: layer/effect wiring restrictions (`layer_captures_borrow`, `service_wiring`, `missing_provider`) may force layout changes; many small packages and layers may hurt compile time and binary size. Verify with topic 49. UNVERIFIED.
- DST only covers code inside the simulation. Real SQLite/Postgres, TLS, WebSocket, and UDP adapters still need contract and integration tests; a passing simulator says nothing about them.
- Determinism leaks easily: any wall-clock read, OS entropy, thread interleaving, hash-map iteration order, or hidden I/O inside `hearth.app` breaks replay. Enforce pure-core review and keep all ports explicit.
- A per-channel single writer is correct and simple but can bottleneck a very hot channel or a fleet hub; shard by channel from day one and keep cross-channel operations non-atomic (one command, one channel) where possible.
- Over-porting: each port is a compile/ownership seam. If a boundary has one adapter and no fake, keep it as a plain function in the shell.
- Copying whole channel state per event in a functional style would allocate on every message; mutate actor-owned state in place with `evolve`, keep `decide` pure and reading views, and reserve functional rebuilds for replay/snapshots.
- Full deterministic simulation of server + fleet is a large investment (TigerBeetle/FoundationDB teams built runtimes for it). Start with core + fake ports; do not promise fleet-level DST in v1.
