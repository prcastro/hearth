# 37 — pkg/pg and sql.pg spike

## Recommendation
Use `pkg/pg` + `sql.pg` for Hearth's PostgreSQL backend. Both `sql.pg` and `sql.sqlite` implement
the same `sql.Db` seam, so core code stays dialect-agnostic and the dual adapter is cheap. Keep
dialect-only features (LISTEN/NOTIFY, COPY, SQLite WAL/pragma) behind ports; core must not use
`sql.pg.Pg` or `sql.sqlite.Sqlite`. For v1 use `127.0.0.1` TCP (`pkg/pg` has no Unix socket and
`dial_tcp` is IPv4-only, source-read): `sslmode=disable` on loopback, or `Prefer` with explicit
trusted roots. Blood TLS/crypto is pre-alpha and unaudited (`pkg/pg/README.md:1`): do not expose
Postgres on an untrusted network. Behind a PgBouncer transaction pool set
`PoolConfig.stmt_cache: .Off` (`pkg/sql/pg/README.md:62`).

Exact working test (compiled and ran with Blood 0.0.25, live PostgreSQL 17.12):
```blood
namespace app
priv const PG_URL: str = "postgres://alice:secret@127.0.0.1:55437/app?sslmode=disable"
priv fn roundtrip(name: str) -> () needs { sql.Db } fails { sql.Error } {
    sql.exec_script("DROP TABLE IF EXISTS spike; CREATE TABLE spike(id BIGINT PRIMARY KEY, v TEXT)")?
    let _ = sql"INSERT INTO spike(id, v) VALUES(${1i64}, $name) RETURNING id".exec()?
    let v: str = sql"SELECT v FROM spike WHERE id = ${1i64}".scalar<str>()?
    assert v == name
}
test "spike dual adapter and pg wire" {
    provide { std.sys.Host } {
        provide { std.sys.Clock.Live, sql.sqlite.Memory } {
            roundtrip("sqlite")?
        }
        let cfg: pg.Config = pg.Config.from_url(PG_URL)?
        let conn: pg.Conn = pg.connect(cfg)?
        defer conn.close()
        let rs: Vec<pg.QueryResult> = conn.simple_query("SELECT 1")?
        assert rs.len() == 1u64
        let pool: sql.pg.Pool = sql.pg.Pool.open_url(PG_URL)?
        defer pool.close()
        provide { sql.pg.Pooled(pool) } {
            roundtrip("pg")?
        }
    }
}
```
Exact manifest (`app/package.blood`) and grants (`workspace.blood`, must be root):
```blood
Package {
    name: "app"
    entry: "app.main"
    caps: [.Clock, .Fs, .Net, .Random, .Stdio, .Env, .Scheduler, .Process]
    deps: [
        Dep { name: "sql", caps: [.Clock] }
        Dep { name: "sql.sqlite", caps: [.Clock, .Fs, .Stdio] }
        Dep { name: "sql.pg", caps: [.Clock, .Fs, .Net, .Random] }
        Dep { name: "pg", caps: [.Clock, .Fs, .Net, .Random] }
    ]
    test_deps: [Dep { name: "verify" }]
}
Workspace {
    members: ["app", "pkg/**"]
    grants: [
        Grant { via: ["sql.pg", "pg"], caps: [.Clock, .Fs, .Net, .Random] }
        Grant { via: ["sql.pg", "sql"], caps: [.Clock] }
        Grant { via: ["pg", "tls"], caps: [.Fs] }
        Grant { via: ["pg", "tls.io"], caps: [.Fs, .Net] }
        Grant { via: ["sql.sqlite", "bsqlite"], caps: [.Clock, .Fs, .Stdio] }
    ]
}
```
## What worked (live PostgreSQL 17.12, docker `postgres:17`, SCRAM-SHA-256, plain TCP)
- Direct `pkg/pg`: `connect`, multi-statement `simple_query`, extended `exec`/`query` with
  `Param.text`/`Param.null`, statement-cache hit, SQLSTATE `23505`/`42601` via `Error.Server`,
  `Conn.tx` commit/rollback, `Conn.savepoint`, `Pipeline` (`run_pipeline`), `copy_in_chunks`/
  `copy_out_chunks`, `listen`/`notify`/`poll_notification` (`pkg/pg/conn.blood:541,620,678,687,390,407,494`;
  `pkg/pg/tx.blood:110,158`; `pkg/pg/pipeline.blood:439`; `pkg/pg/copy.blood:152,291`).
- `sql.pg`: `Pool.open_url`, `warmup`, bounded `acquire` (`Error.Busy` with `acquire_timeout_ms=0`),
  `Pooled`, migrations, batch, `@derive(sql.Row)` with bool/i64/f64/null/text/bytes,
  `@derive(sql.Table)` CRUD, `Update`, `InTx` nested savepoint (`pkg/sql/pg/layer.blood:25,67`;
  `pkg/sql/pg/pool.blood:298,303,530`).
- SSL: default `Prefer` fell back to plain when server SSL was off; `Require` gave
  `Error.Tls("server refused SSL/TLS connection")`; wrong password gave `Error.Server` SQLSTATE
  `28P01`. Successful TLS 1.3 handshake and cleartext-password auth were NOT tested: UNVERIFIED.
## API parity with sql.sqlite
Shared and passed on both adapters with the same `needs { sql.Db }` helpers: `sql"..."`,
`query_as/one/opt`, `scalar`, `scalar_opt`, `exec`, `exec_script`, `returning_one`, `column`,
`where_all/opt/eq/ge`, `sql.list`, `Update`, `sql.tx`/`tx_write` (commit/rollback), `sql.InTx`
nested savepoint, `Batch.run`, `sql.migrate`, `sql.Table` CRUD, `?` placeholder rewriting. Quirks:
- `TxMode.ReadOnly`: PG enforces `READ ONLY` (INSERT -> `sql.Error.Transaction`); SQLite maps it
  to `BEGIN DEFERRED` and INSERT **succeeds** (`pkg/sql/sqlite/convert.blood:46`). Never rely on
  ReadOnly for safety on SQLite.
- Failed batch: both return `UniqueViolation`; PG uses an implicit transaction so the earlier
  insert rolls back (count 0), SQLite keeps it (count 1) (`pkg/sql/pg/README.md:71`).
- Error mapping: missing table `42P01` -> `.Usage` on PG (SQLite `.NotFound`); dropping a
  referenced table `2BP01` -> `.Internal` (`pkg/sql/pg/convert.blood:21`). Use
  `Pg.last_server_error` for SQLSTATE detail.
- JSONB `?`: parameterless `col ? 'a'` works; mixing it with `?` binds (`... ? ?`) failed
  `Error.Syntax { at: 24 }` because both `?` were rewritten (`pkg/sql/pg/convert.blood:135`).
  Workaround verified: raw SQL `... ? $1::text` with `sql.text`.
- `TxMode.Immediate` has no eager write lock on PG (`pkg/sql/pg/convert.blood:79`); direct helpers
  inside `InTx` are not auto-savepointed; nested `sql.tx`/`savepoint` under `InTx` are.
- `@derive(sql.Table)` needs explicit `create_table_sql(.Postgres)`: `.Sqlite` emits
  `INTEGER PRIMARY KEY` (32-bit on PG) where PG needs `BIGINT PRIMARY KEY`.
- Dialect caps: max binds 32,767 PG vs 32,766 SQLite; `nulls_first_on_asc`, `has_any_array`,
  `has_set_default` differ (`pkg/sql/error.blood:29`).
- PG-only extras: `Pg.begin_with/notify/stats/last_server_error/clear_stmt_caches`, `Pool.Lease`
  for LISTEN/COPY. SQLite-only extras: `Sqlite` pragma/WAL/checkpoint service.
## Dual adapter cost
Non-test source: `pg` 6,977 lines + `sql.pg` 1,721 + `tls` 14,526 + `pool` 1,103;
`sql.sqlite` 2,101 + `bsqlite` 113,059. Release builds with isolated `BLOOD_CACHE_DIR`, single
run on shared 16-core arm64; cold = empty cache; warm = one-line edit with deps cached; stripped
size identical to unstripped; all binaries ran exit 0:
| variant | cold build | warm rebuild | stripped binary |
|---|---|---|---|
| sqlite only | 12.56 s | 0.20 s | 4,558,856 B (4.35 MiB) |
| pg only | 6.19 s | 0.21 s | 1,507,792 B (1.44 MiB) |
| both | 14.31 s | 0.47 s | 5,719,336 B (5.45 MiB) |

## Risks
- Blood TLS/crypto and SCRAM are early pre-alpha/unaudited (`pkg/pg/README.md:1`); TLS success,
  verify-full, custom roots, and cleartext-auth refusal were not exercised: UNVERIFIED.
- No Unix socket; IPv4-only TCP dial in `pkg/pg` (source-read; IPv6 dial UNVERIFIED).
- `sql.pg` keeps one `last_server_error` snapshot per pool; concurrent errors overwrite it.
- Full working tests: `/tmp/opencode/hearth-r/37/app/{parity,edge,spike}_tests.blood`.
