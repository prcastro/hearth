# 36 — bsqlite FTS5 (SPIKE)
## Recommendation

Use `pkg/bsqlite` FTS5 with an **external-content table** + triggers for v1 search at 200k
messages. Measured: index 200k messages in **9.1–10.9 s** (45–54 µs/msg, single transaction,
WAL + `synchronous=NORMAL`), file **28.6 MB** (body 14.4 MB, FTS `_data` blocks 6.9 MB), rare-term
BM25 query **0.07 ms**, but common-term BM25 + sort **~48 ms** (e.g. `hello` matches 21,704 docs).
Index each message once, keep `messages` authoritative, rank with `bm25(messages_fts)` and limit
to 20. Budget for slow common-word queries; channel filtering narrows hits but did not avoid the
match scan (~38 ms for 108 hits in one channel). Use a single writer actor and prepared statements;
callers never see FTS internals. Revisit at 1M+ messages or if common-term search must be <20 ms.

## Exact working spike

Source: `/tmp/opencode/hearth-r/36/main.blood`; `blood build ftsbench.main -o ftsbench` then
`./ftsbench 200000` (log: `run.log`). Blood 0.0.25 arm64; `blood pkg lock --offline` resolves
`pkg/bsqlite` at tag `v0.0.25`. Full spike is ~350 lines; core exact pieces:
```blood
Package {
    name: "ftsbench"
    entry: "ftsbench.main"
    deps: [
        Dep { name: "bsqlite", source: .Blood, caps: [.Clock, .Fs, .Stdio] }
    ]
}
```
```sql
CREATE TABLE messages(id INTEGER PRIMARY KEY, channel_id INTEGER NOT NULL,
  author_id INTEGER NOT NULL, body TEXT NOT NULL);
CREATE VIRTUAL TABLE messages_fts USING fts5(body, content='messages',
  content_rowid='id', tokenize='unicode61 remove_diacritics 2');
CREATE TRIGGER messages_ai AFTER INSERT ON messages BEGIN
  INSERT INTO messages_fts(rowid, body) VALUES (new.id, new.body); END;
CREATE TRIGGER messages_ad AFTER DELETE ON messages BEGIN
  INSERT INTO messages_fts(messages_fts, rowid, body)
  VALUES ('delete', old.id, old.body); END;
CREATE TRIGGER messages_au AFTER UPDATE OF body ON messages BEGIN
  INSERT INTO messages_fts(messages_fts, rowid, body)
  VALUES ('delete', old.id, old.body);
  INSERT INTO messages_fts(rowid, body) VALUES (new.id, new.body); END;
```
```blood
priv fn finish_ok(move st: bsqlite.Statement, mut db: bsqlite.Database)
    needs { std.sys.Fs } fails { bsqlite.Error } {
    match bsqlite.Statement.finish(move st, mut db) {
        .Closed => (),
        .Failed(e) => fail e,
        .WrongOwner(still) => match bsqlite.Statement.release_closed(move still) {
            .None => fail .Usage,
            .Some(live) => { finish_ok(move live, mut db)?; fail .Usage },
        },
    }
}
let db = bsqlite.Database.open_writer_trusted(path, dir)?
defer bsqlite.Database.close(move db)
let st = db.prepare("SELECT m.id, bm25(messages_fts) AS score FROM messages_fts JOIN messages m ON m.id = messages_fts.rowid WHERE messages_fts MATCH ?1 AND m.channel_id >= ?3 ORDER BY score LIMIT ?2")?
let run: Result<(), bsqlite.Error> = try {
    st.bind(1, bsqlite.OwnedVal.text("hello"))?
    st.bind(2, bsqlite.OwnedVal.Int(20))?
    st.bind(3, bsqlite.OwnedVal.Int(0))?
    while st.step(mut db)? == .Row { let _ = st.column(1)? }
    st.reset(mut db)?
}
finish_ok(move st, mut db)?
if run is .Err(e) { fail e }
```
## Measured numbers (shared 16-core arm64 VM; 2 full runs)

| Metric | Result |
|---|---|
| Seed/insert 200k msgs, one txn, WAL+NORMAL | **9.06 s / 10.86 s** (45.3 / 54.3 µs per msg, ~18–22k msg/s) |
| DB after seed/checkpoint | **28,626,944 B (27.3 MiB)**; body 14,388,475 B; `_fts_data` 1,712 rows, 6,881,101 B; `_fts_docsize` 200k rows |
| Reopen trusted (no admission walk) | 0.24 ms |
| `hello` (21,704 matches), `deploy` (21,611), `bug` (21,495) -> 20 | best **47.9–62.5 ms** (run-1 48.3–48.4; run-2 noisy) |
| `"server deploy"` (215) / `hello deploy` (2,282) / `"depl"*` (21,611) | best **26.8–27.4 / 29.7–30.3 / 48.3–48.9 ms** |
| rare marker `xylophoneitem` (1 match) | best **0.070–0.071 ms** |
| `hello` chan 42 (108 matches) -> 20 / `ORDER BY m.id` | best **37.6–37.9 ms** / **15.4–19.7 ms** |
| UPDATE 1,000 rows, one txn (trigger delete+insert) | **165–211 ms** (~0.17–0.21 ms/row); revision matches 1000 |
| DELETE 1,000 / DELETE 20,000 rows, one txn | **51–59 ms** / **879–1,812 ms**; rows 179,001; file still **28,626,944 B** |
| Build (cached, unchanged) / binary | **0.20 s** / **4,577,704 B**, stripped aarch64 PIE |
| Interop (Python sqlite3 3.45.1) | `PRAGMA integrity_check` ok; FTS5 `integrity-check` ok; counts agree |

Corpus: 200k synthetic messages, 6–17 words from a 96-word chat vocabulary, 200 channels,
5,000 authors, plus `itemN`/`tagN`. BM25 orders all matches before LIMIT; channel filter did not
avoid the scan. Shared-VM timings vary; duplicate bodies create score ties. DELETE 20k leaves file
size unchanged because freed pages stay on the freelist (no VACUUM).

## Blood source anchors

- `pkg/bsqlite/README.md:48`: FTS5 modes (content-bearing, contentless, external content with
  `content_rowid`), tokenizers `[porter] unicode61`, `columnsize=1`, `detail=full`; `prefix=`
  fails; other virtual tables refused; no `EXPLAIN`/`ATTACH`/`ANALYZE`.
- `pkg/bsqlite/fts5/fts5.blood:594-615,636-743`: DDL parser; only `porter`/`unicode61`.
- `pkg/bsqlite/fts5/dml_match.blood:218-250`: only `pgsz` and `delete`; `rebuild` is `Unsupported`.
- `pkg/bsqlite/fts5/fts5_tests.blood:127-139,170-171,379`: trigram, `prefix=`, `detail=none`,
  `columnsize=0`, `UNINDEXED` rejected; direct `UPDATE ft`/`DELETE FROM ft` rejected;
  `rebuild` -> `Error.Unsupported`. `:35-41,258-275`: external-content schema/triggers; its
  `AFTER UPDATE ON notes` reindexes metadata updates (use `AFTER UPDATE OF body`).
- `pkg/bsqlite/fts5/bm25.blood:4-5,56-110`: BM25 k1=1.2, b=0.75; `bm25_tests.blood:230-241`:
  external-content BM25.
- `pkg/bsqlite/database.blood:87,170,730` (`open_writer`, `close`, `query_params`);
  `session/statement/exec.blood:35,777,890,950` (`prepare`, `step`, `reset`, `finish`).

## Risks

- **No rebuild/optimize/integrity-check command.** Tokenizer or `search_text` changes cannot call
  FTS5 `rebuild`; drop/recreate the virtual table and reinsert, or migrate. Old tokens remain in
  segments until compaction/row delete.
- **External-content drift.** Without triggers (or explicit `'delete'` with old values), edits
  and deletes leave stale matches; missing base rows can raise `Corrupt` on column read. Keep
  triggers and hydrate every hit from `messages` before returning.
- **Common-term latency is linear in match count** (~48 ms for 21k matches at 200k rows); channel
  permissions did not cut this near zero. Guard with time/channel windows or a candidate budget;
  scaling to 1M messages is UNVERIFIED.
- **Restricted SQL:** no OR/NOT/NEAR `MATCH` (`fts5_tests.blood:340-350`), no trigram/prefix,
  no `snippet()/highlight()` (topic 09); CJK needs app-side tokenization.
- Timings are noisy on the shared VM; full `open_writer` admission on a 28 MB DB was not measured
  (used `open_writer_trusted`, vetted local files only). Cold build not remeasured; topic 35
  reports ~22 s for a similar bsqlite-only binary. WAL `NORMAL` can lose recent commits on power
  loss. All numbers are UNVERIFIED beyond 200k rows.
