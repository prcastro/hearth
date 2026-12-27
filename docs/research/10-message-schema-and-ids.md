# 10. Message schema and IDs

## Recommendation

**Two IDs per message: a global 64-bit snowflake `id`, and a per-channel `seq`.**
Nothing relies on wall-clock ordering.

- **`id` (i64 snowflake):** 42 bits ms since a Hearth epoch (2025-01-01 UTC), 10 bits
  node id (0-1023), 12 bits per-ms counter. Positive i64, time-sortable, needs only a
  node-id lease from the central server. JSON as string (JS precision), u64 on wire.
  Use for users, channels, guilds, attachments, events.
- **`seq` (i64, per-channel):** assigned by the channel's single writer inside the
  insert transaction. Authoritative order, immune to clock skew/node id. Gaps from
  rollbacks allowed; never reuse. **All pagination, sync, unread and read state key on
  `(channel_id, seq)`.**
- **Idempotency:** client sends random 128-bit `nonce`; unique `(author_id, nonce)`
  returns the original message on retry. Clients never choose `id` or `seq`.
- **Rejected:** ULID/UUIDv7 as PK (128 bits or 26 chars vs 8 bytes, no i64); per-channel
  `seq` alone (can't key reactions/search/cross-channel refs/fleet); timestamp order.

```sql
CREATE TABLE channels_seq (channel_id BIGINT PRIMARY KEY, next_seq BIGINT NOT NULL DEFAULT 1);
CREATE TABLE messages (
  id BIGINT PRIMARY KEY, channel_id BIGINT NOT NULL, seq BIGINT NOT NULL,
  author_id BIGINT NOT NULL, thread_root_id BIGINT,
  body TEXT NOT NULL, body_text TEXT NOT NULL, reply_count INT NOT NULL DEFAULT 0,
  edited_at BIGINT, edit_count INT NOT NULL DEFAULT 0,
  deleted_at BIGINT, deleted_by BIGINT, nonce BLOB, created_at BIGINT NOT NULL,
  UNIQUE (channel_id, seq), UNIQUE (author_id, nonce));
CREATE INDEX msg_main ON messages (channel_id, seq) WHERE thread_root_id IS NULL;
CREATE INDEX msg_thread ON messages (thread_root_id, seq) WHERE thread_root_id IS NOT NULL;
CREATE TABLE message_revisions (
  message_id BIGINT NOT NULL, revision INT NOT NULL, editor_id BIGINT NOT NULL,
  body TEXT NOT NULL, body_text TEXT NOT NULL, edited_at BIGINT NOT NULL,
  PRIMARY KEY (message_id, revision));
CREATE TABLE reactions (
  message_id BIGINT NOT NULL, emoji TEXT NOT NULL, user_id BIGINT NOT NULL,
  created_at BIGINT NOT NULL, PRIMARY KEY (message_id, emoji, user_id));
CREATE TABLE read_state (
  user_id BIGINT NOT NULL, channel_id BIGINT NOT NULL,
  last_read_seq BIGINT NOT NULL DEFAULT 0, mention_seq BIGINT NOT NULL DEFAULT 0,
  thread_root_id BIGINT NOT NULL DEFAULT 0, muted BOOLEAN NOT NULL DEFAULT FALSE,
  PRIMARY KEY (user_id, channel_id, thread_root_id));
```

Partial indexes work in both engines; `read_state.thread_root_id = 0` is the channel timeline, a real root id is per-thread state; `body` is canonical block JSON (topic 23), `body_text` is search/preview text.

### Behaviour

- **Send:** one tx: increment `channels_seq` (`RETURNING`), insert message with `seq`,
  add outbox event (`channel_id, seq, id`), bump `reply_count` on thread reply. The
  writer serializes, so committed `seq` is monotonic per channel.
- **Pagination:** keyset only, never OFFSET. Latest: `WHERE channel_id=? AND
  thread_root_id IS NULL ORDER BY seq DESC LIMIT 51`; older `seq < :cursor`; newer
  `seq > :cursor ORDER BY seq ASC LIMIT 51`. Extra row gives `has_more`. Thread:
  `WHERE thread_root_id=? AND seq > :cursor ORDER BY seq ASC`. O(log n).
- **Sync/resume:** client keeps `last_seq` per channel; if below server minimum
  (purged) fall back to a history page. Non-message mutations (edits, reactions, read
  state) need a separate per-community event order (topic 11).
- **Edits:** append full snapshot to `message_revisions`, update `edited_at`,
  `edit_count`, `body`/`body_text`; emit `message.updated`. `seq` never changes. Cap
  revisions (e.g. 50) and retention.
- **Deletes:** soft delete: set `deleted_at`/`deleted_by`, replace `body` with
  tombstone, keep `id`, `seq`, `thread_root_id`; replies stay attached. Purge
  revisions/reactions; async hard-delete after retention.
- **Reactions:** upsert/delete on `(message_id, emoji, user_id)`, broadcast delta and
  count; emoji as NFC string, custom emoji by id later.
- **Threads:** reply is a normal message in the same channel with `thread_root_id` and
  its own channel `seq`. One stream = one order, trivial sync; main timeline excludes
  replies via partial index. `reply_count` is a recomputable cache. Do not create a
  hidden channel per thread in v1 (Discord does; multiplies permission and read-state
  rows); promote to channel only if a thread grows huge.
- **Unread:** `last_read_seq` is "seen up to". Count is a range scan over
  `(channel_id, seq)` where `seq > last_read_seq`, author != self, not deleted, not
  muted; add a cached counter only if profiling demands. Mentions use `mention_seq`
  plus a mention table `(user_id, message_id, channel_id, seq)` for inbox. Mark-read
  sets `last_read_seq = max(last_read_seq, :seq)`; muted channels keep the cursor but
  no badge (Zulip behaviour).
- **Partitioning:** none in v1; one `messages` table with two indexes (SQLite one file
  per community). Keep seams: immutable monotonic `id`/`created_at`; hot mutable state
  (`read_state`, `channels_seq`, channel metadata) separate from cold bodies. At ~100M
  rows or retention pressure, Postgres monthly RANGE partitions on `created_at` with
  per-channel indexes; recent pages touch 1-2 partitions, old ones detach/archive.
  Hash-by-channel hurts retention. SQLite archives old ranges to read-only files behind
  the storage port. Cassandra `seq/10000` bucketing is only for wide-column stores.
- **Fleet:** node id from central lease. On startup/clock rollback wait a ms or burn
  the counter; overflow spins to next ms; large backward jump refuses/alerts. The
  channel writer owns `seq`; forwarded sends get `seq` from the owner. DM ownership
  must be one writer (central v1 can own all).
- **Later:** attachments keyed by `(message_id, blob_hash)`; FTS over `body_text`; E2EE stores ciphertext in `body` and drops `body_text`; bots are a normal `author_id` with a bot flag.

## Evidence

- Discord snowflake: 42-bit ms, 5-bit worker, 5-bit process, 12-bit increment; IDs as strings for JS precision: https://docs.discord.com/developers/reference
- ULID spec (128-bit, 48-bit ms + 80-bit random, 26-char base32, monotonic within ms only by increment): https://github.com/ulid/spec
- Zulip uses server-assigned sequential message IDs; `GET /messages` anchors on an id with `num_before`/`num_after`; unread is per-message flags with `unread_msgs` by conversation capped at 50,000 ids: https://zulip.com/api/get-messages , https://zulip.com/api/register-queue , https://zulip.com/api/update-message-flags , https://github.com/zulip/zulip/blob/main/docs/subsystems/unread_messages.md
- Slack `ts` is unique per channel; threads via `thread_ts`; edits expose only `edited`; deletes are hidden events with `deleted_ts`, replies keep placeholder: https://docs.slack.dev/messaging/retrieving-messages , https://docs.slack.dev/reference/events/message , https://docs.slack.dev/messaging/modifying-messages
- Keyset pagination `(chat_id, id)` is one index range scan, stable under inserts, `LIMIT 51` for `has_more`, UUIDv7/ULID as cursor: https://mvano.com/courses/chatex/05-repositories/keyset-paging , https://github.com/mutazag/chatter/blob/main/docs/adr/007-cursor-based-pagination.md
- Cassandra-style `(conversation_id, seq/10000)` partition buckets (~100 MB) are wide-column advice, not needed for SQLite/Postgres v1: https://interviewsmate.com/learning/system-design/design-chat-system/chat-message-storage-ordering-and-ids

## Risks

- **Snowflake clock/node bugs** can duplicate IDs; needs lease + rollback guard and
  tests. Fallback if fleet coordination is unwanted: 16-byte binary UUIDv7. UNVERIFIED
  which is faster in Blood `pkg/sql.sqlite`/`pkg/pg` (topics 34/37).
- **Channel `seq` writer is a hot serialization point**; batch inserts per tx. UNVERIFIED
  throughput (topic 30).
- **Non-message events** need their own ordered stream or reconnect resync (topic 11).
- **DM ownership in a fleet** unresolved: one owner per DM `seq`.
- **Retention/hard-delete vs tombstones** is a product decision; schema allows either.
- **Unread with `seq` gaps/imports:** range count (`seq > last_read_seq`), not
  `max_seq - last_read_seq`.
