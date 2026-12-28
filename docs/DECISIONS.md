# Hearth: decisions

Decided before the design is written. Research behind each one is in `docs/research/NN-*.md`.

## Threads (owner requirement, v1)
Modelled on Google Chat's in-line threads.
- Any top-level message in a channel, group or DM can start a thread. Replies do not appear in the main timeline.
- The root message shows reply count, recent participants, last reply time and an unread mark. Selecting it opens the thread in a side pane next to the conversation. On narrow windows the pane replaces the timeline.
- One level deep: a reply cannot have its own thread. The server rejects it. A reply can quote another message.
- Every message has `thread_id`: 0 for top level, otherwise the root message ID. Replies use the channel's own sequence, so sync, ordering and resume need no second mechanism.
- Index `(channel_id, thread_id, seq)` serves both the main timeline (`thread_id = 0`) and one thread.
- The root stores `reply_count` and `last_reply_seq`, updated in the same transaction as the reply.
- Read state is per user and channel for the main timeline, and per user and thread for followed threads.
- A user follows a thread by starting it, replying, being mentioned in it, or choosing Follow. They can unfollow. Only followers get thread unread marks. A mention always notifies.
- A Threads view lists followed threads, unread first.
- Threads inherit the channel's permissions. `reply_in_threads` is a separate permission from `send_messages`.
- Deleting a root that has replies leaves a tombstone, so the thread stays readable.
- Bots and agents can answer in a thread, which is their default for long exchanges.

## Server
- One binary with modes `solo` (default), `node` and `hub`. Nodes dial out. How a fleet works is in `docs/FLEET.md`. Each channel has exactly one owning server. Local use continues when the hub is down.
- SQLite through `bsqlite`, behind a storage port. One writer, WAL, `synchronous=FULL`, group commit. Persist before broadcast. Postgres is a later adapter.
- Durable event log with client cursors for resume, trimmed, with `resync_required`. Replay re-checks permissions.
- IDs: 64-bit snowflake plus per-channel `seq`. IDs are strings in JSON.
- JSON over WebSocket, derived with `std.Json`, pinned by golden files. Encode once per event, send the same bytes to all.
- The server never fetches URLs posted by users.

## Permissions
- Roles with bitmasks and per-channel overwrites. Deny beats allow within the role layer. Owner and admin bypass. Timeout masks last.
- Nobody grants what they lack or edits a role at or above their own.

## Accounts
- Argon2id, hashed opaque token per device, invite-only sign-up, single-use first-admin token. Bots are accounts with `kind = bot` and scoped tokens.

## Text and media
- Markdown (GFM) source is the stored form. The client renders with `pkg/md`; the server only scans for mentions. Shared test cases keep both in agreement.
- Raw HTML is shown as text. Only `http` and `https` links open. Linked images and video load on click, in a fixed-size box.
- Video uses the system `ffmpeg` as a subprocess, falling back to a link.
- Messages can carry attachments in the protocol from v1; upload comes later.

## Voice and streams
- Voice is encrypted between each person and the server, not end to end: the relay decrypts every packet and encrypts it again for each listener, so whoever runs the server can listen to calls. It does not decode or mix the sound. End-to-end calls come later. Every packet names its stream type and codec.
- v1 codec is G.722 at 16 kHz. Opus is the first planned addition. ALSA is loaded at run time and optional.
- Game sharing will be its own session with per-person view, controller and keyboard/mouse grants, revocable by the host.

## Crypto
- `std.crypto` behind one internal interface, tested with published vectors. It is unaudited, and the README must say so.

## Builds and size (owner requirement)
- Ship the normal speed-optimised release build. No `--opt z`.
- Record stripped binary size, cold build time and rebuild time after a small edit at every review.
- After each Opus review, look for ways to shrink the binaries. Keep a reduction only if benchmarks show no performance loss.

## Database layout
- One SQLite database per deployed server. The hub has its own small one. Every record carries its community ID, so splitting into one file per community stays possible.
- `sql` with the `sql.sqlite` adapter. Messages are clustered: `WITHOUT ROWID`, primary key `(channel_id, thread_id, seq)`. A secondary index with `ORDER BY ... LIMIT` reads the whole range in bsqlite, so hot paging must use the primary key. A test guards this.

## End-to-end encryption (owner requirement, v1)
Applies to every DM and group. Community channels stay readable by the server. Blood's unaudited crypto is accepted because this is a prototype.
- Method: sender keys, which is how WhatsApp encrypts groups. One mechanism serves DMs and groups. Payloads carry a version byte so MLS can replace it.
- Each device has an Ed25519 identity key, a signed X25519 agreement key and one-time X25519 keys. Private keys never leave the device.
- For each sealed channel, each sending device makes a sender key: a random chain key that steps forward with HKDF for every message, plus its Ed25519 signature. It hands the key to each other device through an encrypted letter (X25519 with the agreement key and a one-time key, HKDF, ChaCha20-Poly1305).
- Messages: ChaCha20-Poly1305, signed by the device. Associated data binds channel, thread, author, device, key ID and chain index, and for edits the message ID, so the server cannot move or replay text.
- Channel `epoch` grows when members or their devices change. The server refuses a sealed message with an old epoch (`StaleEpoch`), so a removed person never receives a usable key. Senders make a new key at every epoch, and also after 500 messages or 7 days.
- New members cannot read earlier messages. A new device of the same person gets the stored sender keys from one of that person's online devices, then reads history from the server's ciphertext.
- The client stores sender keys, not a message database. Someone who steals an unlocked device can read what it could read, as with any messenger that keeps history. Losing every device loses the history. A recovery key comes later.
- Trust: first use is accepted, both people can compare a safety number, and a new device shows a notice in the conversation. A changed key under a known device ID is never accepted: the server refuses a different identity, the client keeps the old key for history and warns that the server may be dishonest or damaged. A lost or mismatched key file with a saved session requires signing in as a new device.
- Reactions in sealed channels are encrypted too: `emoji` carries ciphertext and clients group after decrypting.
- The server still sees members, group name, times, sizes, thread and quote IDs, and the mention list the sender supplies.
- Not possible in sealed channels: server search, moderation by reading, link scanning, compliance export. A bot must be a member with its own keys.
- Calls in DMs and groups are not in v1, because they need the same protection first.

### Reading history and refusing replays
- The client stores no message text, so it must be able to decrypt any message of a key again, in any order, after a restart. A stored receiver key therefore stays at the index where it was handed over and never moves forward. A sender key covers at most 500 messages, so deriving from the start is cheap; a cache may speed it up but is never needed for correctness.
- Consequence: someone who steals a device's stored keys can read everything those keys cover. This was already accepted above.
- Replay is refused by the reader, not by deleting keys: each `(device, key ID, index)` belongs to exactly one message ID, and a receiver key is bound to its owning device. If the server shows the same triple under a second message ID, the client marks the second one as invalid.
- Associated data also binds a purpose (message, edit, reaction) and, for edits and reactions, the target message ID, so one kind cannot be passed off as another.
- The mention list and quote ID that matter to the reader are inside the encrypted payload. The outer copies only drive server notifications and are not trusted by the client.

### Second-round encryption fixes on r2
- Sealed channel IDs are remembered on disk per server; a channel ever seen as a direct, group or explicitly sealed channel never goes back to plain text through a reset, restart, removal/recreation or kind change. Unreadable sealed state fails toward refusing sends.
- Direct chat member pairs are pinned in the keyring and group member changes are noticed; a changed key warning is never lost when another new device is accepted. New devices compare a short code derived from the device ID and keys across the old notice, the new device screen and the CLI.
- Letters that a server could not deliver are skipped and retried, and resend replies are restricted to approved current devices of remembered members with a per-sender limit. Sender start records keep original chain positions after rotation or resend.
- The key file is only re-read when another writer changed it (tracked by a store revision), keeping per-message work independent of key file history size; size and name bounds keep hostile records from breaking the file.

### One cipher
ChaCha20-Poly1305 everywhere: messages, letters and voice. `std.crypto` can open it without allocating, which it cannot do for AES-GCM, and it runs in constant time without special hardware. Hearth never contains its own cipher code; `pkg/vault` only calls `std.crypto`.

### Mentions
The sender's client lists the mentioned IDs, because it already parses the message. For open channels the server keeps only those whose `<@ID>` token is in the text and who may see the channel. `<@everyone>` is claimed with the community's own ID and needs `MENTION_ALL`. The server does not parse Markdown.

## What encryption does not protect against
- The server decides who is a member and which devices exist. It can add or keep a member, or change a device list, and the client will follow what it is told.
- A new device gets new messages right away, with a notice in the conversation; the first use of a device is trusted until the person checks it.
- The server can hold back messages, or show an older version of an edited message, so two people may see a different past.
- Replays are recognised only for the last 20,000 opened messages; a very old message played again as new can be accepted after that.
- Hand-over letters after the first have no one-time key, so a later leak of the agreement key can expose those later letters if the server kept them.
