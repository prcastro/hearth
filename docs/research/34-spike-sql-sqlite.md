# 34. SPIKE: pkg/sql.sqlite (file DB, migrations, transactions, prepared statements, paging)

## Recommendation

`pkg/sql.sqlite` works for a single-binary chat server, but the schema must respect the pure-Blood `bsqlite` planner:

- **Cluster messages by `(channel_id, seq)` in a `WITHOUT ROWID` table** (or use an integer per-channel PK) and page with `WHERE channel_id = ? AND id < ? ORDER BY id DESC LIMIT 50`. At 1M rows (100k/channel) that is **51 us/page** (2000 pages in 102 ms). The same query on a normal rowid table with a secondary index on `(channel_id, id)` costs **1.54 ms/page** (3.09 s) — 30x slower — and `OFFSET` paging degrades linearly to 102 ms at offset 90k.
- **Writes:** one transaction per ~100 rows gives **~90k rows/s** with default WAL+NORMAL; single autocommit inserts give 8k-20k/s (50-120 us each). `synchronous=FULL` drops single inserts to **~220/s** (4.5 ms each) and 100-row batches to 16k-24k/s. Keep NORMAL for chat and accept losing recent commits on power loss, or make FULL an explicit option.
- **Prepared statements:** `sql"..."` uses the per-connection LRU statement cache (cap 64); inside one transaction it was **1.3-1.4x faster** than `PrepareMode.Never` (138k vs 96k and 118k vs 83k rows/s). Use `sql"..."` for repeated SQL, `PrepareMode.Never` for one-offs.
- **Migrations:** `sql.migrate` applies 3 DDL migrations in 3.6-6.8 ms, re-run is a 0.04 ms no-op, a changed applied migration fails `MigrationMismatch { version }`. `tx_write` commits on return and rolls back on error. `foreign_keys` is ON by default.
- **`EXPLAIN QUERY PLAN` is refused by bsqlite**; measure with timings instead.

## Exact `package.blood` (root `caps` omitted = all; narrow it in production)

```blood
Package {
    name: "app"
    version: "0.1.0"
    entry: "app.main"
    deps: [
        Dep { name: "sql", source: .Blood, caps: [.Clock] }
        Dep { name: "sql.sqlite", source: .Blood, caps: [.Clock, .Fs, .Stdio] }
    ]
    grants: [
        Grant { via: ["sql.sqlite", "bsqlite"], caps: [.Clock, .Fs, .Stdio] }
    ]
}
```

`blood pkg lock` verified 3 deps; `Grant { via: ["sql.sqlite", "sql"] }` is rejected because `sql` is already a direct `Dep`. Full verified sources (no comments): `/tmp/opencode/hearth-r/34/app/main.blood` (benchmark) and `spike_tests.blood` (4 tests pass). Exact core excerpts:

```blood
let migs: Vec<sql.Migration> = [
    sql.Migration { version: 1i64, name: "channels", up: "CREATE TABLE channels(id INTEGER PRIMARY KEY, name TEXT NOT NULL, created_at INTEGER NOT NULL)" },
    sql.Migration { version: 2i64, name: "messages", up: "CREATE TABLE messages(id INTEGER PRIMARY KEY, channel_id INTEGER NOT NULL, author_id INTEGER NOT NULL, body TEXT NOT NULL, created_at INTEGER NOT NULL)" },
    sql.Migration { version: 3i64, name: "messages_channel_id_id", up: "CREATE INDEX messages_channel_id_id ON messages(channel_id, id)" },
]
provide { sql.sqlite.Open(path, .{}) } {
    let n: u64 = sql.migrate(migs.view_of())?
    sql.sqlite.Sqlite.pragma_exec("synchronous = FULL")?
    let _ = sql.tx_write(|mut tx: sql.Tx| -> u64 {
        for j in 0..100u64 {
            let k: u64 = base + j
            let ch: i64 = ((k % 10u64) + 1u64).to_i64()
            let _ = tx.exec(sql"INSERT INTO messages(channel_id, author_id, body, created_at) VALUES($ch, $au, ${BODY}, $ts)")?
        }
        100u64
    })?
}
let rows: Vec<MsgRow> = sql"SELECT id, channel_id, author_id, body, created_at FROM messages WHERE channel_id = $channel AND id < $prev ORDER BY id DESC LIMIT 50".query_as<MsgRow>()?
```

Tests verified (`blood test`: 4 passed): migration idempotency + tamper -> `MigrationMismatch { version: 1 }`, `tx_write` rollback on failure then commit, FK violation on missing parent, file DB pragmas `journal_mode == "wal"`, `synchronous == 1`, `foreign_keys == 1`, then `FULL == 2`.

## Measured

Linux arm64 (Armv8.2), Blood 0.0.25, `blood build --release`, shared 16-core host, single-threaded, `readers: 0`. Two runs where repeated; expect +-20-30% host noise.

- **Build:** cold with fresh `--db` store **15.59 s wall** (128.68 s user, 2.48 s sys, 1.56 GB max RSS); warm unchanged **0.10 s**; release binary **4,798,288 B** (4.58 MiB), already stripped (`strip` leaves size unchanged). Removing `.blood` but reusing the shared compiler cache gave 3.8-19 s, so use `--db` for cold numbers. Cold compiles `sql`, `sql.sqlite` and pure-Blood `bsqlite` from scratch.
- **Pragmas after `Open(path, .{})`:** `journal_mode=wal`, `synchronous=1` (NORMAL), `foreign_keys=1`, `busy_timeout=5000`. Migrations: 3 applied in 3.55 / 6.77 ms; re-run 0.04 ms; schema = `schema_migrations`, `channels`, `messages` + 1 index.
- **Inserts per second** (143-byte body, 10 channels, 1000 authors, fresh file per scenario):

| scenario | run 1 | run 2 | ns/row |
|---|---|---|---|
| single autocommit, NORMAL | 20,128 | 8,238 | 50k-121k |
| single autocommit, FULL | 221 | 219 | ~4.5M |
| tx of 100 rows, NORMAL | 90,269 | 88,371 | 11k |
| tx of 100 rows, FULL | 23,774 | 15,992 | 42k-63k |
| 1M rows in tx of 100, NORMAL (rowid table) | 77,954 (12.83 s) | 61,108 (16.36 s) | 13k-16k |
| 1M rows in tx of 100, NORMAL (`WITHOUT ROWID`) | 102,314 (9.77 s) | 93,060 (10.75 s) | 10k |
| 50k rows in one tx, prepared `sql"..."` | 138,720 | 117,719 | 7.2k-8.5k |
| 50k rows in one tx, `PrepareMode.Never` | 95,602 | 83,059 | 10.5k-12k |

- **Reads from 1M messages** (rowid table `messages`, PK `id`, index `(channel_id, id)`; 1000 point reads = 6 ms = 6.3 us/query; full 100k-row channel scan = 174 ms): keyset 50-row pages per channel = **1.54 ms/page**, 2000 pages (100k rows) in 3.09 s (adding `AND id > 0` changed nothing: 3.12 s); global keyset by PK `id` = **32 us/page**, 2000 pages in 64 ms; `ORDER BY id DESC LIMIT 50 OFFSET n` = 2.8 ms (n=0), 13.0 ms (10k), 57.2 ms (50k), 101.8 ms (90k).
- **Query-cost diagnostic** (1M rows): no ORDER BY `WHERE channel_id=1 LIMIT 50` = 37 us; range width 100 (`id > 499000 AND id < 500000`) = 46 us; width 50k = 284 us; width 500k = 2.04 ms. Cost scales with the whole qualifying range: the planner reads the range instead of stopping after LIMIT (UNVERIFIED cause; `EXPLAIN` unsupported, bsqlite README:48).
- **Same data in `WITHOUT ROWID` PK `(channel_id, id)`** (1M rows): keyset 2000 pages in 102 ms = **51 us/page**; OFFSET 44 us / 6.4 ms / 35.4 ms / 72.0 ms at 0/10k/50k/90k; full channel scan 75 ms (1.3M rows/s); file 293,842,944 B vs 173,301,760 B for the rowid table (+69% disk, no secondary index).

## Evidence (Blood source, v0.0.25)

- `pkg/sql/sqlite/README.md:7` defaults WAL/NORMAL/FK, readers=0, busy_ms=5000, `StmtCache.Lru{64}`; `:11` bounded per-connection LRU statement cache, `Sqlite` peer service; `:40-44` writer slot/serialization, readers pool, nested-tx `InTx` rule.
- `pkg/sql/sqlite/layer.blood:107,130,155` `Open`/`Memory`/`MemoryWith` layers; `:44-47` options.
- `pkg/sql/README.md:167` migrations checksums; `:194` Open can lose last commits, FULL flushes; `:195` fixed-hash grouping/joins DoS caveat; `:198-199` one migrator, `InTx` requirement.
- `pkg/sql/query.blood:668-672` static-shape queries auto-hash to `stmt_id`; `pkg/sql/db.blood:28-36` `PrepareMode.Auto/Never/Always`.
- `pkg/bsqlite/README.md:48` unsupported includes `EXPLAIN`, `WITH RECURSIVE`, `ANALYZE`; `:50` WAL NORMAL defers flush to checkpoint.

## Risks

- **Planner cliff (biggest):** any per-channel pagination on a secondary index is O(qualifying rows) per page in this engine. Verify the chosen message schema (topic 10's normal rowid table + `msg_main` index is the dangerous shape) with the real query at 1M rows.
- **No concurrency measured:** all numbers are single-threaded with `readers: 0`; multi-thread write contention and `readers: 4` behavior are UNVERIFIED.
- **Durability:** default NORMAL can lose recent commits on power failure (`pkg/sql/README.md:194`).
- **Disk & build:** `WITHOUT ROWID` is 1.69x larger and duplicates rows; cold build 15.6 s wall and 1.56 GB RSS for deps, 4.8 MB binary before app code. Shared-host timings are noisy.
- **UNVERIFIED:** index usage on other query shapes (joins, threads, unread counters, FTS5), prepared-cache benefit on reads, `trusted: true`, and crash/WAL recovery under this schema.
