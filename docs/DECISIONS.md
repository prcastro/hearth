# Hearth: decisions

Decided before the design is written. Research behind each one is in `docs/research/NN-*.md`.

## Backward compatibility (owner decision, 2026-12-28)
Client and server changes may break backward compatibility in either direction, including changes to the wire protocol. We can require everyone to upgrade together and remove obsolete paths. This policy stays in effect until the owner explicitly changes it. The 1.0 release is a likely time to revisit it.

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

## Sharing messages
- [Forward](research/53-forward-delivery.md) creates an independent top-level copy on the current server. The sender [confirms the audience](research/56-sharing-ui.md) because everyone at the destination can read the copy. Preserve the body without notifying mentions again. Encrypt private copies, including the forwarded label, for the destination.
- Copy link shares only a reference. The [source server checks access](research/54-message-lookup.md) for each reader. [Across a fleet](research/55-message-link-identity.md), use the same hub account on two existing connections. Pasting a link never opens a connection.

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
- [Voice processing](research/52-voice-processing.md): Opus at 48 kHz mono, 20 ms per packet, over the existing UDP relay. All callers must upgrade together. The desktop app links libopus and RNNoise statically. ALSA is loaded at run time and optional.
- Level speech at the microphone, apply the user's microphone volume, then limit peaks before encoding. RNNoise is optional because it adds about 20 ms. Keep speech processing out of game and system audio.
- [Live screens](research/57-live-screens.md) use VP8 over the same encrypted UDP relay. Up to four callers with Speak permission may each share one source with the call. Muting a microphone does not stop a screen. Stop on loss of permission or connection; require a fresh choice to start again. The operator can see shared screens. Revisit WebRTC for a browser client, adaptive forwarding or large webcam grids.
- Wayland capture calls the ScreenCast portal over D-Bus and reads frames from PipeWire inside the app. `libdbus-1` and `libpipewire-0.3` are loaded when someone starts sharing, so the app still starts without them. Ask only for shared memory, not GPU buffers. Map buffers in Hearth: xdg-desktop-portal-wlr does not mark them readable, so PipeWire's own mapping crashes. PipeWire 1.6 can rarely deliver buffers without memory. End the share when that happens, or when the stream stays paused, and require a fresh choice. Do not reconnect the stream: that crashes xdg-desktop-portal-wlr 0.8.1.
- Game sharing will be its own session with per-person view, controller and keyboard/mouse grants, revocable by the host.

## Crypto
- `std.crypto` behind one internal interface, tested with published vectors. It is unaudited, and the README must say so.

## Builds and size (owner requirement)
- Ship the normal speed-optimised release build. No `--opt z`.
- Record stripped binary size, cold build time and rebuild time after a small edit at every review.
- After each Opus review, look for ways to shrink the binaries. Keep a reduction only if benchmarks show no performance loss.

## Database layout
- One SQLite database per deployed server. The hub has its own small one. Channels, roles and members carry their community ID; messages and reads carry only their channel ID, so splitting into one file per community needs a lookup through `channels`.
- `sql` with the `sql.sqlite` adapter. Messages are clustered: `WITHOUT ROWID`, primary key `(channel_id, thread_id, seq)`. A secondary index with `ORDER BY ... LIMIT` reads the whole range in bsqlite, so hot paging must use the primary key. A test guards this.

## End-to-end encryption (owner requirement, v1)
Applies to every DM and group. Community channels stay readable by the server. Blood's unaudited crypto is accepted because this is a prototype.
- Method: sender keys, which is how WhatsApp encrypts groups. One mechanism serves DMs and groups. Payloads carry a version byte so MLS can replace it.
- Each device has an Ed25519 identity key, a signed X25519 agreement key and one-time X25519 keys. Private keys never leave the device.
- For each sealed channel, each sending device makes a sender key: a random chain key that steps forward with HKDF for every message, plus its Ed25519 signature. It hands the key to each other device through an encrypted letter (X25519 with the agreement key and a one-time key, HKDF, ChaCha20-Poly1305).
- Messages: ChaCha20-Poly1305, signed by the device. Associated data binds channel, thread, author, device, key ID and chain index, and for edits the message ID, so the server cannot move or replay text.
- Channel `epoch` grows when members or their devices change. The server refuses a sealed message with an old epoch (`StaleEpoch`), so a removed person never receives a usable key. Senders make a new key at every epoch, and also after 500 messages or 7 days.
- New members cannot read earlier messages. A new device of the same person waits until an existing trusted device vouches for it or the person approves it on the old device; the old device then hands over the stored sender keys, and the new device reads history from the server's ciphertext. Contacts never hand keys to a waiting device.
- The client stores sender keys, not a message database. Someone who steals an unlocked device can read what it could read, as with any messenger that keeps history. Losing every device loses the history. A recovery key comes later.
- Trust: first contact accepts the devices the server lists the first time, both people can compare a safety number, and later new devices are trusted only through a vouch from a device already trusted for that person, directly or by a chain. A device nobody vouched for waits: contacts send only to trusted devices and give it nothing, and its messages are marked "not confirmed". A changed key under a known device ID is never accepted: the server refuses a different identity, the client keeps the old key for history and warns that the server may be dishonest or damaged. A lost or mismatched key file with a saved session requires signing in as a new device; a normal new login on the same server account keeps known devices, vouches, verified marks, members and sealed channel IDs, and only creates new private keys for the new device.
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
- Remembered members are one record per sealed channel, direct or group, checked for every key hand-out whatever kind or privacy the server reports; group member changes are noticed and a changed key warning is never lost when another new device is accepted. New devices compare a code of at least 80 bits over user ID, device ID and both public keys, shown in groups of five digits across the old notice, the new device screen, CLI output and CLI trust, which requires the confirmed code before approving.
- Letters a server could not deliver are skipped and retried; a full mailbox is left out after a few tries, shown, and caught up later without stopping the conversation. Resend replies go only to trusted, non-removed current devices of remembered members with a per-sender limit. Sender start records keep original chain positions after rotation or resend.
- The key file is only re-read when another writer changed it (tracked by a store revision), keeping per-message work independent of key file history size; size and name bounds keep hostile records from breaking the file.

### One cipher
ChaCha20-Poly1305 everywhere: messages, letters and voice. `std.crypto` can open it without allocating, which it cannot do for AES-GCM, and it runs in constant time without special hardware. Hearth never contains its own cipher code; `pkg/vault` only calls `std.crypto`.

### Mentions
The sender's client lists the mentioned IDs, because it already parses the message. For open channels the server keeps only those whose `<@ID>` token is in the text and who may see the channel. `<@everyone>` is claimed with the community's own ID and needs `MENTION_ALL`. The server does not parse Markdown.

### Third-round design

The third review showed that some rules were wrong by design, not only in code. These are the new rules.

- **Vouching.** A person's new device is vouched for by one of their devices: approving it on the old device signs a statement (user, new device ID, new identity key, new agreement key) with the old device's identity key, and the server stores and serves it with the device record. Another person's client gives keys to a new device only if a device it already trusts for that person vouched for it, directly or through a chain. Honest additions then need nothing from contacts.
- **A device nobody vouched for waits.** Contacts keep sending to the person's trusted devices and give the waiting device nothing: no new keys, no old keys. The conversation says so. If the person lost every device, the contact can accept the new one after comparing the safety number; that is the only other way in. Messages from a waiting device are shown with a clear "not confirmed" mark and never under a verified mark.
- **First contact** still accepts the devices the server lists the first time, because nothing better is known. The safety number is what checks this. All later changes follow the two rules above.
- **What is known about people survives a new login.** Signing in again, for any reason, keeps the known devices, vouches, verified marks, direct pairs, group members and sealed channel IDs of that server account. Only this device's own private keys are new. Losing that file is the only way back to first contact, and the window says so.
- **Device comparison code.** At least 80 bits, over user ID, device ID and both public keys, in groups that are easy to read aloud. No short codes: a six-digit code can be searched in seconds.
- **One record of remembered members** for every sealed channel, direct or group, checked for every key hand-out whatever kind or privacy the server reports. A person added to a group is announced in the window and on the command line.
- **The request decides, not the answer.** A message in an answer or event is used only if its channel and thread match what was asked for or the place it is stored; whether it must be sealed is decided by the place where it will be shown.
- **Order.** The sealed note carries a number that grows by one for each message of that device in that conversation (channel and thread), across keys, epochs and restarts. The reader compares it with the neighbours it knows from the same device, both before and after, also after a restart and in older history. A disagreement or a repeated number never hides the text: the message is shown with the mark "The order of these messages can't be confirmed". An edit carries the number of the message it changes. The order between messages of different people is chosen by the server and is not protected; the same goes for messages it holds back. Observations are indexed per device, channel and thread by message ID, sequence and order, so opening a page compares only indexed neighbours and the mark is stored beside the open state instead of in the message text. The client keeps up to 200,000 recent observations per key file; at that limit the oldest observations are forgotten. Re-opening old history learns its observations again in display order, so forgetting can lose an old warning but never adds a warning that the order does not show.
- **Nothing honest becomes unreadable** because a server was restored from a backup, a letter was lost, a mailbox was full or a device is gone. Lost keys are sent again to any trusted device that had them. A device whose mailbox is full is left out after a few tries, shown as such, and caught up later; it never stops the conversation.

## What encryption does not protect against
- The server decides who is a member and which devices exist. It can add or keep a member, or list a device, but after first contact another person's client trusts a new device only when an already trusted device vouched for it; an unvouched device waits and receives no keys, and messages from it are marked "not confirmed".
- A vouched new device gets new messages with a notice in the conversation; first contact is trusted until the person compares the long comparison code or safety number.
- The server can hold back messages, or show an older version of an edited message, so two people may see a different past.
- Replays are recognised only for the last 20,000 opened messages; a very old message played again as new can be accepted after that.
- Hand-over letters after the first have no one-time key, so a later leak of the agreement key can expose those later letters if the server kept them.
