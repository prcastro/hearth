# 08 - SQLite vs Postgres for chat at scale

## Recommendation

**Ship SQLite as the v1 default and only bundled database. Keep PostgreSQL as an optional external-server adapter behind the storage port, targeted at multi-host enterprise fleets and HA.**

The v1 server is one binary on one host. SQLite removes the database process, connection pool, network hop, and backup service from the install. Chat writes are small sequential appends; fan-out, presence, and voice are memory and network bound, not database bound. Most teams fit far below one writer's ceiling.

Use it correctly:

- `PRAGMA journal_mode=WAL`, `synchronous=FULL` by default, `busy_timeout=5000`, `foreign_keys=ON`. Offer `synchronous=NORMAL` only as an explicit "accept recent loss on power cut" mode.
- **One writer actor per database file.** All writes go through one thread/queue; readers use separate short-lived read transactions. Never let two connections race to write.
- **Batch commits.** The writer actor drains queued messages for up to ~1-2 ms (or N commands) and commits them in one transaction, then acknowledges all after commit. This is SQLite's equivalent of group commit and removes per-message fsync cost while keeping durability.
- Keep transactions tiny and local. Never hold one across WebSocket sends, attachment I/O, hashing, or LLM/streaming work.
- SQLite files live on local disk only, never on NFS/SMB/shared volumes.

### Growth path

1. **One SQLite file** per server. Single-node communities, DMs, small and medium self-hosted servers.
2. **SQLite shard fleet**: one database file per community (or a slot of communities) on the same host, one writer actor per file. This multiplies write lanes across cores and isolates noisy communities. Fleet nodes own their community shards locally; the central server holds identity, routing, and fleet control, not every community's message log.
3. **PostgreSQL adapter** when any trigger fires: writers on more than one host; HA/failover, read replicas, or PITR required; sustained durable write latency over target after batching and sharding; concurrent heavy analytics/reporting jobs; or an admin requires grants/audit/DB-level ops. Enterprise fleets and large public communities are the expected first users.

Reserve the switch now: SQL behind a storage port, no SQLite-only SQL leaking into the core, no reliance on `rowid` or SQLite row ordering, application-generated IDs (topic 10), search behind its own port (FTS5 vs Postgres FTS, topic 09), and a conformance test suite every adapter runs.

## Evidence

- SQLite official: WAL permits one writer and many readers; all WAL processes must share memory and be on one host; WAL does not work over a network filesystem. Checkpointing can be starved by overlapping readers, growing the WAL without bound. `synchronous=NORMAL` in WAL is consistent but may lose recently committed transactions on power loss; `FULL` is durable; application crashes lose nothing under either. https://sqlite.org/wal.html https://sqlite.org/pragma.html#pragma_synchronous
- SQLite official guidance: good fit for low/medium traffic (conservative 100K hits/day, demonstrated ~10x that), not for multiple hosts writing the same DB or high write concurrency; sharding into separate files is the documented escape hatch. https://www.sqlite.org/whentouse.html https://www.sqlite.org/useovernet.html
- Single-file write cost and batching (third-party benchmark, 200-400 byte message rows, ~4 ms fsync): WAL+FULL per-row commit 1,149 rows/s vs batch-of-100 8,555 rows/s; WAL+NORMAL 10,892/s vs 65,922/s batched. https://www.ainomam.com/post/sqlite-agent-state-wal-synchronous-durability
- Multi-writer contention (third-party, 5 s runs): SQLite without `busy_timeout` produced 1.49M locked errors at 4 writers and 1.62M at 16; with timeout 5,192 / 5,249 / 4,929 inserts/s at 1 / 4 / 16 writers vs PostgreSQL 3,855 / 10,676 / 22,208. https://getmind.io/blog/sqlite-vs-postgresql/
- Tail latency is SQLite's real weakness: one benchmark had worst commit 1.1 ms at 1 writer, 237 ms at 2, 1,702 ms at 8, against Postgres 5.7 / 5.7 / 8.3 / 11.2 ms. Another measured WAL p99 commit 3.1 s at 4 writers because SQLite's busy handler retries rather than queues; a single writer actor fixes both. https://cstsolution.com/blog/sqlite-or-postgres https://zeroexp.dev/library/sqlite-locking-model
- Chat-specific benchmark (300k messages, Python, shared host):
  - One SQLite file with fsync per message: ~900 durable messages/s; 16 threads ~898/s, 64 threads ~914/s.
  - SQLite file per chat, fsync per message: 4,430/s at 16 threads and 12,208/s at 64 threads.
  - Without per-message fsync, one file did 9-15k/s; reads of last 20 messages p50 0.03 ms.
  https://github.com/Pranjal2041/swarmchat/blob/main/bench/RESULTS.md
- PostgreSQL group commit (third-party, PostgreSQL 16.2, pgbench single-row inserts, `synchronous_commit=on`): 1 client 754 commits/s, 32 clients 9,754 commits/s, 16 commits shared per WAL sync. Asynchronous commit reached 18,487/s at 1 client but loses the last ~600 ms of commits on crash. https://db.curionode.com/recovery/group-commit/ https://www.postgresql.org/docs/current/wal-async-commit.html
- PostgreSQL `commit_delay` tuning only gave ~1.4-1.9x under a throttled-IOPS disk (1,576 -> 2,738 tps at best); group commit is the main mechanism. https://www.cybertec-postgresql.com/en/commit_delay-performance-postgresql-benchmark/
- PostgreSQL 18 async I/O improved cold-cache read scans 2-3x; it is read-only, index scans do not use it yet, and defaults were contested. It helps large scans/backlog queries, not message inserts. https://www.postgresql.org/about/news/postgresql-18-released-3142/ https://vondra.me/posts/tuning-aio-in-postgresql-18/
- PostgreSQL connection model: process per connection, default `max_connections` 100, per-connection memory and PgBouncer pooling. That is real operational weight for a "one tiny binary" product. https://www.postgresql.org/docs/current/runtime-config-connection.html https://www.pgbouncer.org/features
- Real self-hosted chat: Mattermost requires PostgreSQL as its primary database; Zulip is PostgreSQL + Redis + RabbitMQ + Memcached and recommends remote PostgreSQL for hundreds of DAU; Synapse says SQLite is testing-only and almost everyone should use PostgreSQL. Useful evidence both that PostgreSQL is the accepted growth path and that it is expensive to require on day one. https://docs.mattermost.com/deployment-guide/server/prepare-database https://zulip.readthedocs.io/en/latest/production/requirements.html https://element-hq.github.io/synapse/latest/setup/installation.html
- At extreme scale: Discord stores trillions of messages on ScyllaDB (partitioned by channel and time bucket), after Cassandra hot partitions and toil; message inserts p99 ~5 ms, historical reads p99 ~15 ms. This confirms channel+time partitioning and request coalescing matter at the top end; it does not argue against SQLite or Postgres for Hearth's target sizes. https://discord.com/blog/how-discord-stores-trillions-of-messages/

### SQLite settings summary

| Setting / practice | Value | Why |
| --- | --- | --- |
| `journal_mode` | `WAL` | readers never block the writer; snapshot reads |
| `synchronous` | `FULL` default; `NORMAL` opt-in | FULL survives power loss; NORMAL can lose recent commits |
| `busy_timeout` | `5000` ms on every connection | a stray second writer waits instead of failing |
| `foreign_keys` | `ON` | integrity at low cost |
| `wal_autocheckpoint` | default 1000 pages | keep WAL bounded; monitor it |
| writer model | one actor + batched transaction | ordered per-channel sequence, one fsync per batch |
| reader model | pooled readers, short transactions | avoid checkpoint starvation |
| backups | `VACUUM INTO` snapshots + WAL shipping/Litestream | single file is not a backup |

## Risks and open questions

- **Single-host availability.** A SQLite file has no built-in failover. Litestream-style shipping has a loss window of about one sync interval (third-party power-cut test lost 0.1-0.7 s; default interval 1 s), and restoring takes time. Do not sell this as HA; HA is a PostgreSQL feature. https://litestream.io/how-it-works https://mitjamartini.com/en/posts/2026/10/sqlite-resilience-on-hetzner
- **Checkpoint starvation and disk growth.** A long-running read transaction or overlapping readers keep the WAL from resetting; never hold readers open across network sends or slow client writes. Add periodic WAL-size metrics and a safe checkpoint job. https://sqlite.org/wal.html
- **Head-of-line blocking.** One slow write transaction delays every writer. Enforce a transaction budget, batch-bound batch size, and move slow work (search indexing, thumbnails, bot/LLM calls, media) off the message commit path.
- **Durability choice must be explicit.** Default `FULL` with batching gives one fsync per batch; `NORMAL` trades the last committed messages on power loss for speed. Make this an admin setting with a clear warning, not a hidden default.
- **Migration cost is mostly SQL and search.** FTS5 queries/schema, upserts, JSON, boolean types, and migration tooling differ from PostgreSQL; if search is built on FTS5, swapping to Postgres FTS/trigram later is a second port. Keep FTS tokens derivable from a stored canonical source so it can be rebuilt.
- **Sharding adds cross-shard gaps.** Per-community files make cross-community search, global unread counts, and admin exports cross-file operations. Do those in the application/central service on a slower path, not inside the message transaction.
- **UNVERIFIED in Hearth:** No Hearth/Blood benchmark was run here. External numbers vary by disk, fsync latency, and driver; reuse topic 34/35 spikes for our SQLite throughput and topic 37 for `pkg/pg` feasibility. Re-measure group-commit latency and WAL growth on target hardware before publishing capacity targets.
