# 35 — bsqlite directly, without pkg/sql (SPIKE)

## Recommendation

Use `pkg/bsqlite` directly behind Hearth's storage port, wrapped in one small adapter module
that owns linear `Database`/`Statement` lifetimes. It is pure Blood (no FFI, no C SQLite link),
already gives typed binds, prepared statements, WAL, transactions and migrations, and compiles
to a 4.5 MB stripped release binary. Skip `pkg/sql` until we need its pool, statement cache and
typed-row layer; the raw API is fast but strict enough that it should not leak past the adapter.
Keep `synchronous = NORMAL` + WAL + batched commits: single-row FULL is ~38x slower than
batched NORMAL. Search/triggers later reuse the same connection (FTS5 is built in).

## Evidence

Blood 0.0.25 arm64, staged workspace `std`, `pkg/bsqlite`, `pkg/verify`, `app`; spike source
`/tmp/opencode/hearth-r/35/ws/app/main.blood`. Run: `blood build hearthbench.main -o bench`;
`./bench micro <dir>`; `./bench populate <dir> 1000000`; `./bench reads <dir> 200`.

Schema (2 migrations, `PRAGMA user_version`): `messages(id INTEGER PRIMARY KEY, channel_id,
author_id, body TEXT, created_at INT)` + `INDEX(channel_id, id DESC)`, and `message_edits`.

### Exact package.blood

```blood
Package {
    name: "hearthbench"
    entry: "hearthbench.main"
    caps: [.Clock, .Env, .Fs, .Stdio]
    deps: [Dep { name: "bsqlite", caps: [.Clock, .Fs, .Stdio] }]
}
```
Workspace: `Workspace { members: ["std", "pkg/bsqlite", "pkg/verify", "app"] }`
(`verify` only satisfies bsqlite's `test_deps`; no grants needed).

### Exact working API core (full spike file has the rest)

```blood
let db = bsqlite.Database.open_writer(path, "")?
defer bsqlite.Database.close(move db)
let _ = db.exec("PRAGMA journal_mode = WAL")?
let _ = db.exec("PRAGMA synchronous = NORMAL")?
let _ = db.exec("PRAGMA foreign_keys = ON")?

let st = db.prepare("INSERT INTO messages(channel_id, author_id, body, created_at) VALUES(?1, ?2, ?3, ?4)")?
let run: Result<u64, bsqlite.Error> = try {
    st.bind(1u32, .Int(chan))?
    st.bind(2u32, .Int(author))?
    st.bind(3u32, bsqlite.OwnedVal.text(body))?
    st.bind(4u32, .Int(ts))?
    if st.step(mut db)? != .Done { fail bsqlite.Error.Corrupt }
    st.reset(mut db)?
    0u64
}
let fin = match bsqlite.Statement.finish(move st, mut db) {
    .Closed => .Ok(()), .Failed(e) => .Err(e),
    .WrongOwner(orphan) => { bsqlite.internal.release_statement(move orphan); .Err(bsqlite.Error.Usage) },
}
match run { .Err(e) => { let _ = fin; fail e }, .Ok(v) => match fin { .Ok(_) => v, .Err(e) => fail e } }

let rd = bsqlite.Database.open(path)?
let q = rd.prepare("SELECT id, channel_id, author_id, body, created_at FROM messages WHERE channel_id = ?1 AND id < ?2 ORDER BY id DESC LIMIT 50")?
// bind channel/cursor, loop while q.step(mut rd)? == .Row, read q.column(0)?, q.reset(mut rd)?
```

### Measured numbers (one shared arm64 VM; 3–5 runs)

| Metric | Result |
|---|---|
| Release cold build (fresh `--db`) | **22.38 s** |
| Release warm, no source change | **0.08 s** |
| Release incremental after one-line edit | **7.61 s** |
| Dev cold build (`--dev`) | **12.95 s** |
| Release binary / `strip -s` | **4,525,824 B (4.32 MiB)** / same (already stripped) |
| Dev binary / `strip -s` | 11,744,096 B (11.20 MiB) / 8,790,064 B (8.38 MiB) |
| Links | libc, libm only (dynamic aarch64 PIE) |
| 2 migrations (empty db) | open+WAL+migrate 16–41 ms; migrate 1–5 ms |
| Single insert, autocommit, `FULL` | **~228 rows/s** (4.2–4.6 ms/commit) |
| Single insert, autocommit, `NORMAL` | **~16.5k rows/s** |
| Batched by 100, `FULL` | **~15.2k rows/s** |
| Batched by 100, `NORMAL` | **~60.1k rows/s** |
| Load 1M messages (50k-row txns, NORMAL) | **5.97–6.38 s** (~157–168k rows/s), file 117 MiB |
| Paged reads, 1M db: 200 pages × 50 rows, cursor query | **median 74 ms** (70–75), **0.37 ms/page**, ~135k rows/s |

Inserts: 2,000 rows single / 20,000 rows batch-100 per case; `sqlite3` confirmed
`count(*)=1000000`, `integrity_check=ok`, and the read query plan is
`SEARCH messages USING INDEX idx_messages_channel (channel_id=? AND id<?)`.

### Blood source anchors

- `pkg/bsqlite/README.md`: API, file format, durability, limits, unsupported SQL.
- `pkg/bsqlite/database.blood:87` `open_writer`, `:316` `exec`, `:341` `exec_params`,
  `:497` `transaction_immediate`, `:730` `query_params`, `:755` `query`, `:170` `close`.
- `pkg/bsqlite/session/statement/exec.blood:35` `prepare`, `:777` `step`, `:890` `reset`,
  `:950` `finish`; `value.blood:667` `OwnedVal`, `:671` `OwnedVal.text`.
- No FFI: `pkg/bsqlite/README.md` "Pure-Blood SQLite 3 reader, transaction engine and WAL writer".

## Risks

- Not upstream SQLite: README lists unsupported SQL (`WITH RECURSIVE`, `RIGHT/FULL/NATURAL`
  joins, `REGEXP`, custom collations, `ATTACH`, `ANALYZE`, `EXPLAIN`, UTF-16, non-FTS5 virtual
  tables, `ORDER BY` in aggregates). Validate every feature we plan to ship.
- Linear `Statement` must be finished on every path, and `RETURNING` rows are not commit acks;
  finish errors must be checked. A failed publish requires close+reopen; never assume absence.
- `open_writer` runs full B-tree admission; use `open_writer_trusted` only for vouched local
  files. Default hash key is all-zero: use `open_writer_with_key` for untrusted queries.
- Do not mix with C SQLite on the same inode in one process; file-format interop was checked
  only across processes (`sqlite3` after close). Single-writer contention, busy retries,
  concurrent readers and FTS5 throughput are UNVERIFIED here.
- Numbers are from a shared 16-core VM (50 agents); cold-build time is noisy. The task-34
  numbers were not yet available, so this uses its own documented schema and cursor query.
