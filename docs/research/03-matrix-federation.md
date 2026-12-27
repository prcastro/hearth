# 03 Matrix: federation, state resolution and performance pain

## Recommendation

Do not copy Matrix's replicated room DAG with multi-writer state resolution. It is the
most expensive part of Matrix (lines of spec, CVEs in 2025, state resets in live rooms,
database tables that grow forever).

For Hearth:
- One authoritative writer per channel (the owning server, or an owner node elected with
  an epoch/lease). State changes (roles, membership, permissions) are ordered commands in
  that channel's log, not concurrently authored events that must be merged.
- Nodes in a fleet are authenticated replicas/clients of the owner. No event-graph merge.
- Copy Matrix's good ideas instead: signed events with content hashes (audit, relay through
  semi-trusted nodes), server signing keys, sync tokens, sliding-sync (server sends only a
  window of rooms, not all state), lazy-loading membership, and joining a large room from a
  state snapshot rather than replaying history.
- If cross-organization federation is ever needed, make it a read-only or gateway path
  (bridge to Matrix) rather than retrofitting multi-master convergence onto Hearth.
- v1 permission model: one owner/admin list per channel with monotonic version; do not
  build a state-resolution-like tiebreaker.

## Evidence

Matrix model (what to avoid):
- Events are signed PDUs with `prev_events` and `auth_events`; room state is resolved from
  the states after all `prev_events`, with a fixed algorithm: power events, unconflicted
  map, auth chain difference, full conflicted set, reverse topological power ordering,
  mainline ordering, iterative auth checks.
  https://spec.matrix.org/v1.18/rooms/v2/
- 2025 "Project Hydra" (room version 12) had to change that algorithm after real state
  resets in public rooms (#rust, TWIM, Techlore, Furrytech): users re-added after leaving,
  access control reverting. State Res v2.1 replays the whole conflicted subgraph; creator
  gets infinite power; room ID becomes the create event hash.
  CVE-2025-49090 (state reset) and CVE-2025-54315 (duplicate create event).
  https://matrix.org/blog/2025/08/project-hydra-improving-state-res/
  https://matrix.org/docs/spec-guides/state-res-2.1/
- The blog states this only affects servers federating with untrusted servers; private
  trusted networks were not affected. That suggests trust boundaries, not consensus
  algorithms, are the line to design around.
- Server-server API surface is large: discovery via `.well-known` / SRV / port 8448, key
  publishing and notary servers, transactions of PDUs and EDUs, auth rules, soft failure,
  server ACLs, policy servers, backfill, third-party invites.
  https://spec.matrix.org/v1.18/server-server-api/

Performance pain:
- Synapse started as one Python process; GIL forced multi-process workers. Workers talk
  to a main process over replication; Redis pub/sub added for multi-writer cache
  invalidation; event persisters sharded by room ID with vector-clock sync tokens; room
  sharding fixed at startup, so persisters cannot be added dynamically. Only after all
  this did send latency drop to mostly <50 ms.
  https://matrix.org/blog/2020/11/03/how-we-fixed-synapse-s-scalability/
- 2017 outage: a single odd event caused hundreds of clients to resync several MB of room
  state (thundering herd), and a returning user with millions of unread messages caused
  parallel DB deletes that locked `event_push_actions` and exhausted filehandles.
  https://matrix.org/blog/2017/02/17/load-problems-on-the-matrix-org-homeserver/
- `/federation/v1/state_ids` was CPU/DB heavy in large rooms with long auth chains;
  requesting servers timed out and retried, compounding load. One back-pagination created
  51 backwards-extremities, each needing a state_ids request costing ~3 minutes of DB time.
  https://github.com/matrix-org/synapse/issues/7893
- Synapse stores room state as `state_groups_state` diffs chained to previous groups, with
  "skip groups" every 31 groups; known bug #3364 creates far more state groups than
  needed, and a separate compressor tool exists to shrink the table. A tuning guide and
  Element ops docs cite examples of 29 GB and 540 GB for this one table (UNVERIFIED
  secondary, not read directly; table itself confirmed in Synapse docs).
  https://raw.githubusercontent.com/element-hq/synapse/develop/docs/usage/administration/state_groups.md
- Joining Matrix HQ over federation took upwards of 12 minutes (and often failed). Faster
  joins took 9 months and still meant partial state everywhere: the codebase assumed
  "all state or none", and caveats included stuck rooms, stuck clients, refusal to start
  with workers, and clients without lazy loading blocking during resync. Result ~30 s.
  https://matrix.org/blog/2022/10/18/testing-faster-remote-room-joins/
- Classic `/sync` returns every room to the client and increment syncs are unbounded;
  large accounts with thousands of rooms could take tens of minutes. Simplified sliding
  sync (MSC4186) exists only to filter a room window server-side.
  https://matrix.org/blog/2024/11/14/moving-to-native-sliding-sync/

Implementations:
- Synapse: stable, long-term supported, scales horizontally with workers plus Postgres.
- Dendrite: Go, maintenance mode (security fixes only, e.g. room v12), no HA/clustering,
  README recommends it for small 10s/100s of users, lacks MSC4186 sliding sync and OIDC.
  https://github.com/element-hq/dendrite
- Conduit: Rust; conduwuit (Conduit fork) was archived; community forks Continuwuity and
  Tuwunel continue, showing churn in the low-resource branch. Reported shares ~1.5%
  Dendrite, ~8.7% Continuwuity, ~2.7% Conduit in a 2026 tally (UNVERIFIED, search summary).
  https://continuwuity.org/ https://github.com/matrix-construct/tuwunel

## Risks

- If Hearth's fleet later requires mutually untrusted organizations to co-own a channel,
  single-owner ordering is insufficient; that is a product split, so reserve a bridge or
  signed-log export rather than changing the core later.
- Single owner needs failover: without an epoch/lease, a network partition gives two
  writers and forked history.
- Old numbers above are Synapse-specific and years old; don't treat them as benchmarks.
- Not being Matrix-compatible means no reuse of Matrix clients, bridges, or bots.
