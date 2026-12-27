# 09 — Search for chat

## Recommendation

- **v1: SQLite FTS5 inside `bsqlite`, one index per server, not per user or channel.** Put search behind a `SearchIndex` port (`index`, `update`, `remove`, `search(query, scope, cursor, limit)`) so a Postgres adapter or an own index can replace it later. No external search server.
- **Tokenize in Blood before the database, for both SQLite and Postgres.** Store a normalized `search_text` column: NFKC, lowercase, fold diacritics, strip control characters, collapse whitespace; for CJK (Han, Hiragana, Katakana, Hangul) emit overlapping **bigrams plus unigrams separated by spaces** so `unicode61` sees tokens. Reason: `bsqlite` rejects `trigram` (and `prefix=`), and `unicode61` treats a spacerless CJK run as one opaque token; app-side bigrams also give SQLite and Postgres identical behavior. Keep a `tokenizer_version` and reindex on change.
- **Index each message once; filter permissions at query time.** Resolve the user's readable channel IDs through the permission port, restrict the FTS query by joining against those channel IDs, rank candidates, then re-check permissions and hydrate from the `messages` table before returning. Never trust an index copy of text for deleted/edited messages.
- **Write the message and its FTS row in the same SQLite transaction**, driven by the single-writer actor. On edit, delete + reinsert; on delete, remove FTS row; run FTS optimize/rebuild periodically to purge stale tokens. No triggers needed.
- **Rank with weighted `bm25()`** (`bsqlite` implements bm25 with k1=1.2, b=0.75) plus a recency tiebreak; build snippets/highlights in Blood from the original message text because `bsqlite` does not implement `snippet()`/`highlight()`.
- **V1 query language:** plain terms, AND/OR/NOT, quoted phrases, `term*` prefix, filters `from:`, `in:`, `before:`, `after:`, `has:`; sort by relevance or time; limit + cursor. No substring, regex, typo tolerance, or vector search in v1.
- **Postgres adapter:** stored generated `tsvector` over the same normalized `search_text` using the `simple` configuration + GIN index; `websearch_to_tsquery`; add `pg_trgm` GIN only if substring/typo search is requested. Accept that ranking differs from SQLite; the port contract tests order properties, not identical scores.
- **Own Tantivy-like index: not v1.** Revisit only if a benchmark (spike 36) shows FTS5 inadequate above roughly 10M messages per server, or ranking/phrase/facet requirements exceed FTS5. Then build immutable segments + tombstones behind the same port; do not add a sidecar server.
- **Vector search later as a separate, optional port** (`EmbeddingIndex`), hybrid with BM25 via reciprocal-rank fusion, always permission-filtered, disabled by default and excluded from E2EE channels. Reserve now: stable message IDs, `channel_id`, `content_hash`, `embedding_model`, `indexed_at`. `sqlite-vec` is pre-v1 and `bsqlite` refuses non-FTS5 virtual tables, so on the SQLite path do brute-force cosine in Blood over the authorized candidate set, or use `pgvector` when on Postgres. Embedding generation is a plugin/LLM-agent concern, not core.

## Schema sketch

```sql
CREATE TABLE message_search (
  message_id INTEGER PRIMARY KEY,
  channel_id INTEGER NOT NULL,
  tokenizer_version INTEGER NOT NULL,
  search_text TEXT NOT NULL
);
CREATE VIRTUAL TABLE messages_fts USING fts5(
  search_text,
  content='message_search',
  content_rowid='message_id',
  tokenize='unicode61 remove_diacritics 1',
  columnsize=1,
  detail=full
);
```

Query shape: `SELECT rowid, bm25(messages_fts, 1.0) AS rank FROM messages_fts JOIN message_search s ON s.message_id = messages_fts.rowid WHERE messages_fts MATCH ?1 AND s.channel_id IN (SELECT channel_id FROM visible_channels) ORDER BY rank, message_id DESC LIMIT ?2`. Do not expose unfiltered `COUNT(*)` or facets; a count leak reveals private-channel content.

## Evidence

Blood source (`/tmp/opencode/blood-src-0.0.25`):

- `pkg/bsqlite/README.md:48`: FTS5 supported for content-bearing, contentless (`content=''`, `contentless_delete=0|1`), and external-content tables, `content_rowid`, `tokenize='[porter] [unicode61 [remove_diacritics 0|1|2]]'`, `columnsize=1`, `detail=full`; other options such as `prefix=` fail; all other virtual tables are refused.
- `pkg/bsqlite/fts5/fts5.blood:1-13`: supported FTS5 DDL and tokenizer options. `pkg/bsqlite/fts5/fts5.blood:594-615`: only `porter` and `unicode61` accepted.
- `pkg/bsqlite/fts5/fts5_tests.blood:127-128`: `tokenize='trigram'` and `porter trigram` return `Error.Unsupported`; `:134` rejects `prefix='2'`; `:282-323` exercises MATCH phrase, prefix, column-scoped queries, external-content reads.
- `pkg/bsqlite/fts5/bm25.blood:1-7`: weighted `bm25()` lowering and evaluation, k1=1.2, b=0.75. No `snippet`/`highlight` implementation exists under `pkg/bsqlite/` (grep found none).
- `pkg/sql/README.md:3,25`: one query surface with `sql.sqlite` and `sql.pg` adapters. `:193-195`: `sql.pg` crypto is pre-alpha/unaudited; `sql.sqlite` joins use a fixed hash key, so crafted data can slow queries.
- `pkg/bsqlite/fts5/batch_tests.blood:3-30`: FTS5 writes and deletes inside transactions and rollback behavior are tested.

Web:

- SQLite FTS5 docs: external-content/contentless tables, `bm25()`, `highlight()`, `snippet()`, tokenizers, `secure-delete`: https://sqlite.org/fts5.html
- Trigram tokenizer limits: matches only 3+ character sequences and conflicts with `detail=none/column` for tokens longer than 3 chars: https://sqlite.org/fts5.html#the_trigram_tokenizer
- Default `unicode61` drops CJK substring recall because CJK has no spaces, making the whole run one token; trigram fixes it but is unavailable here: https://dev.to/omochi_dev/why-sqlite-fts5s-default-tokenizer-drops-your-japanese-substrings-and-the-one-line-fix-1k2d
- Standard CJK bigram approach (overlapping 2-character sequences, unigram passthrough): https://www.elastic.co/docs/reference/text-analysis/analysis-cjk-bigram-tokenfilter , https://solr.apache.org/guide/solr/latest/indexing-guide/language-analysis.html
- PostgreSQL FTS uses `tsvector`/`tsquery`, GIN index on a stored generated `tsvector` column: https://www.postgresql.org/docs/current/textsearch-tables.html ; limits include 1 MB `tsvector`, 256 positions/lexeme, no more than 16,383 positions: https://www.postgresql.org/docs/current/textsearch-limitations.html
- PostgreSQL default parsers do not segment CJK; extensions (zhparser, pg_jieba, PGroonga, pg_bigm) or app-side n-grams are needed: https://docs-develop.pleroma.social/backend/configuration/howto_search_cjk/ , https://pgroonga.github.io/reference/pgroonga-versus-pg-bigm.html
- `pg_trgm` supports similarity/ILIKE indexes via trigrams and is marked trusted: https://www.postgresql.org/docs/current/pgtrgm.html
- Slack indexes messages by channel type and applies visibility filters at query time; private-channel membership is queried directly; DMs carry member IDs; externally shared channels get per-organization copies: https://slack.com/blog/developers/enterprise-ai-search-with-slack-search
- Discord shards message search by guild for permission locality, and duplicates DM messages per user to serve cross-DM search; it moved from Redis queue/Elasticsearch to PubSub + many smaller cells after dropped messages, bulk failures, cluster overhead, and 2B-doc shard limits: https://discord.com/blog/how-discord-indexes-trillions-of-messages
- Tantivy is a Lucene-like Rust engine with BM25/inverted segments; an own index is a large build and operations commitment: https://github.com/quickwit-oss/tantivy
- `sqlite-vec` is pre-v1 (v0.1.9, 2026-03-31) and works as a loadable SQLite extension with `vec0` virtual tables: https://github.com/asg017/sqlite-vec ; `pgvector` offers HNSW/IVFFlat: https://github.com/pgvector/pgvector

## Risks and open questions

- **UNVERIFIED:** whether the typed `pkg/sql` layer (migrations/query builder) exposes FTS5 virtual tables cleanly; `bsqlite` raw tests prove the engine supports them. Spike 36 must confirm the exact `pkg/sql` path and measure 200k-message indexing/query/delete speed and index size.
- **UNVERIFIED:** behavior of `snippet()`/`highlight()` in `bsqlite`; source has no implementation, so plan to render snippets client-side in Blood.
- **UNVERIFIED:** exact bind-parameter limit and query-planner behavior for large `visible_channels` sets in `bsqlite`; use a temp/CTE table and benchmark. Do not feed user-controlled strings into hash-keyed joins (`pkg/sql/README.md:195`).
- Deleted/edited tokens may remain in FTS segments until merge/rebuild; hydrate every hit from `messages` and treat FTS stored text as untrusted cache. `secure-delete` and contentless-delete-with-external-content are unsupported by `bsqlite` (`fts5_tests.blood:130`).
- Tokenizer changes and CJK bigram tradeoffs affect precision/recall and require a full reindex; version the tokenizer now.
- Dual-adapter ranking parity is impossible to guarantee (bm25 vs `ts_rank`); keep search tests property-based and shared across adapters.
- Vector search raises embedding cost, provider privacy, index freshness, and permission-leak risk; keep it out of v1 and behind an off-by-default port.
- A centralized cross-node search index conflicts with per-server permission locality and future E2EE; v1 should search node-local indexes only.
