# 12 — Gateway wire format: JSON vs MessagePack vs CBOR vs Protobuf vs custom binary

## Recommendation
Use **UTF-8 JSON, one event object per WebSocket text frame** for the v1 gateway.
Keep the transport codec behind a port so a binary encoding can be added later
without touching the core:

- **Envelope** is fixed and tiny: `{"op":<int>,"t":"<event_type>","s":<seq>,"d":{...}}`
  (Discord-style). `op` is envelope kind (dispatch, hello, identify, heartbeat, ack,
  error); `t` names the payload; `s` is the per-connection cursor; `d` is payload.
- **Encode/decode is an adapter** (port): the core speaks typed Blood structs/enums;
  a `JsonCodec` adapter sits at the socket edge. Negotiate encoding in the handshake
  (`?encoding=json` or subprotocol) so `msgpack`/`cbor` can be added later if
  profiling demands it.
- **Reserve binary for media**: voice frames and future file/video chunks use raw
  binary frames or a separate UDP/QUIC path, never base64 inside JSON events.
- **IDs are JSON strings** (snowflake/ULID text). RFC 8259 and JavaScript only
  guarantee exact integers up to 2^53-1; Discord also serializes IDs as strings in
  JSON. Timestamps as integer milliseconds (or ISO-8601 strings, pick one).
- **Versioning**: protocol version in the handshake (`?v=1`) and `READY`
  capabilities. Evolve by adding optional fields; decoders ignore unknown fields and
  use declared defaults. Never change a field's meaning or type in place: add a new
  field or a new `t`; remove fields only after deprecation; publish a JSON Schema.
- **Malformed input**: strict UTF-8, reject duplicate keys on recognized fields, cap
  frame size and nesting depth, return an error event/close code on unknown `op`/`t`.
- **Bots**: JSON is the bot-friendly choice — every language has a parser, `jq` and
  devtools inspect it, and no generated code is needed. Add MessagePack/CBOR only as
  an opt-in v2 optimization, never as the only format.

## Evidence
### What real chat systems put on the wire
- **Discord** offers `json` or `etf` (Erlang External Term Format) and says: "If you
  aren't sure which encoding to use, JSON is generally recommended." ETF exists
  because Discord's backend is Elixir/BEAM; it needs `erlpack` and gets no payload
  compression. Discord supports optional transport compression (`zlib-stream`,
  `zstd-stream`) over JSON; payload is `{op, d, s, t}`. Source:
  <https://docs.discord.com/developers/events/gateway>
- **Slack** Socket Mode is JSON over WebSocket with an envelope carrying
  `envelope_id`, acknowledged by echoing it; the Web API is JSON. Source:
  <https://docs.slack.dev/apis/events-api/using-socket-mode/>
- **Matrix** client-server and federation events are JSON objects, evolved through
  event types and room versions rather than a binary IDL. Source:
  <https://spec.matrix.org/latest/client-server-api/>
- **Zulip** delivers typed JSON events via long-poll (`/api/v1/events`), no WebSocket
  and no binary encoding. Source:
  <https://zulip.readthedocs.io/en/latest/subsystems/events-system.html>
- **Telegram** uses binary TL/MTProto for official clients, but its bot surface is
  the JSON Bot API — the bot ecosystem prefers JSON. Sources:
  <https://core.telegram.org/mtproto/serialize>, <https://core.telegram.org/bots/api>
- **Protocol Buffers** is schema-first: field numbers on the wire, unknown fields
  skipped and preserved, but requires `.proto` files plus code generation and is not
  self-describing. Source: <https://protobuf.dev/programming-guides/encoding/>
- **CBOR** is an IETF standard (RFC 8949), self-describing, with deterministic
  encoding and tags; Appendix E.2 notes MessagePack is similar but "somewhat less
  regular" with an unclear extension mechanism. Neither is human-readable. Source:
  <https://www.rfc-editor.org/rfc/rfc8949.html>
### Size: binary schema-less formats buy little once compressed
Measured locally with a Python script hand-encoding one `MESSAGE_CREATE` event
(channel/author/timestamp fields included; compact JSON, zlib level 6, shortest
MessagePack, shortest CBOR, approximate Protobuf schema with uint64 varint IDs and
omitted defaults). Bytes on the wire, no envelope/framing:

| Event | JSON | zlib-6 | MsgPack | CBOR | Protobuf |
|---|---:|---:|---:|---:|---:|
| 5-byte content | 300 | 209 | 232 | 233 | 103 |
| typical 90-byte content | 381 | 273 | 314 | 315 | 185 |
| 1 KB content | 1295 | 219 | 1229 | 1230 | 1100 |
| 90-byte + one mention | 319 | 213 | 250 | 251 | 113 |

MessagePack/CBOR save only ~5–23% over JSON, and zlib-compressed JSON is smaller
than both at every size tested. Protobuf reaches ~half for short events mostly by
dropping field names and encoding IDs as varints, at the cost of schema management
and codegen. For chat events (small, repetitive keys, text-heavy) transport
compression captures most of the binary gain. Script:
`/tmp/opencode/hearth-r/12/size_test.py` (not durable; reproduce in topic 50).
### Blood 0.0.25 support (read-only source)
- `std.json` has `@derive(std.Json)` typed codecs, dynamic `Value`, `Doc`, `Cursor`,
  `Pull`, and incremental `Framer`; all strict RFC 8259 (`std/json.blood:1-20`).
  Typed decode takes declared defaults for missing fields, skips unknown keys
  (`deny_unknown_fields` opts out), and fails when a recognized field appears twice
  (`std/json.blood:183-246`). That gives additive evolution for free.
- Dynamic DOM keeps duplicates and is last-key-wins (`std/json.blood:10-12`), so
  validate with typed decode or reject duplicates before acting on security fields.
- Binary libraries exist if ever needed: `pkg/msgpack` (bounded decoder, streaming,
  zero FFI), `pkg/cbor` (RFC 8949 deterministic encoder, bounded decoder), `pkg/proto`
  (wire codecs + schema generator), all `caps: []` (READMEs under
  `/tmp/opencode/blood-src-0.0.25/pkg/`). Tooling is not the blocker; topic 50
  measures compile and binary cost.

### Bot friendliness and versioning practice
- JSON is usable directly by Python/JS/Go/Shell bots, webhooks and debugging tools;
  Discord recommends it, Slack Socket Mode is JSON, Telegram's bot API is JSON.
  Binary formats require a library, generated or hand-written schema, and a binary
  viewer; Protobuf also means shipping an evolving `.proto` to bot authors.
- Version via handshake (`?v=1`) plus additive payload fields; Discord versions in
  the path (`/api/v10`) and still evolves resources additively within a version
  (<https://docs.discord.com/developers/reference>). Matrix uses room versions for
  breaking changes. For us: one version integer at connect, document "unknown fields
  ignored", "new `t` values appear", "old clients keep working".

## Risks
- **JSON number precision**: IDs above 2^53 lose bits in JavaScript. Use strings for
  all IDs (RFC 8259 §6; Discord does the same); verify in `@derive(std.Json)` that
  `u64` IDs are not emitted as bare numbers. **UNVERIFIED** until topic 50 tests it.
- **Duplicate keys / parser differentials**: RFC 8259 §4 only says keys SHOULD be
  unique; parsers keep first or last. If two components parse the same bytes, enforce
  one strict parser and reject duplicates (I-JSON RFC 7493; OWASP JSON parser
  differentials).
- **Compression cost/context**: zlib-stream needs a shared context per connection and
  a sync-flush marker; per-message deflate has its own CPU/memory profile. CPU cost on
  our 16-core budget is **UNVERIFIED**; measure before enabling it on every socket.
- **JSON CPU vs hand-written binary**: parsing text allocates and scans bytes. Public
  MessagePack/CBOR benchmarks vary widely and are **UNVERIFIED** here; topic 50 must
  measure Blood std.json vs msgpack/cbor before claiming JSON is fast enough.
- **Schema drift without codegen**: JSON schema errors surface at runtime. Mitigate
  with `@derive(std.Json)` typed decode, JSON Schema export, contract tests and
  golden vectors; never let bots depend on unspecified fields.
- **Custom binary**: rejected; saves bytes only at the cost of bot SDKs, debugging and
  future language ports. Solve bandwidth with compression and batching.
