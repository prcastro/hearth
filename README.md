# Hearth

Hearth is a self-hosted group chat server with a Linux desktop client and a headless client. This repository contains the contracts, decisions, module packages, build tooling and deployment examples.

What is decided is in `docs/DECISIONS.md`.

## Status

A working prototype: the server (`apps/hearthd`), the Linux window (`apps/hearth`) and the command line client (`apps/hearth-cli`). Do not use it for anything private yet: the last fixes to the end-to-end encryption have not been reviewed.

Start with `docs/ARCHITECTURE.md` for how it is built. File sharing, search, game streaming and other operating systems are not built.

## Threads

Any top-level message in a channel, group or direct message can start a thread. Replies do not appear in the main timeline; the root message shows reply count, recent participants, last reply time and an unread mark. Selecting it opens the thread in a side pane beside the conversation, or replaces the timeline on narrow windows.

Threads are one level deep and inherit the channel's permissions. A reply can quote another message, and `reply_in_threads` is a separate permission from `send_messages`. Every message has a `thread_id` (`0` for top level, otherwise the root message ID) and replies use the channel's own sequence. The root stores `reply_count` and `last_reply_seq`. Read state is per user and channel for the main timeline and per user and thread for followed threads. Following happens by starting or replying to a thread, being mentioned in it, or choosing Follow; a mention always notifies. The Threads view lists followed threads, unread first. Deleting a root with replies leaves a tombstone.

## Server and storage

One binary runs in `solo` (default), `node` or `hub` mode. Nodes dial out, each channel has exactly one owning server, and local use continues when the hub is down.

SQLite is used through `bsqlite` behind a storage port: one writer, WAL, `synchronous=FULL`, group commit, persist before broadcast. A Postgres adapter is planned for later. There is a durable event log with client cursors for resume, trimmed with `resync_required`; replay re-checks permissions.

IDs are 64-bit snowflakes plus a per-channel `seq`, written as strings in JSON. Messages are encoded as JSON with `std.Json`, pinned by golden files, encoded once per event and sent as the same bytes to every recipient. The server never fetches URLs posted by users.

One SQLite database is used per deployed server, with a separate small one for the hub. Channels, roles and members carry their community ID; messages carry only their channel ID. The `sql.sqlite` adapter is used. Messages are clustered `WITHOUT ROWID` with primary key `(channel_id, thread_id, seq)`, and hot paging reads through that primary key rather than a secondary index; a test guards this.

## Permissions and accounts

Roles hold permission bitmasks, with per-channel overwrites. Within a role layer, deny beats allow. The owner and administrators bypass permission checks; a timeout masks permissions last. Nobody can grant a permission they lack, or edit a role ranked at or above their own top role.

Passwords use Argon2id. Device logins use a hashed opaque token, one per device. Sign-up is invite-only, with a single-use first-admin token. Bots are accounts with `kind = bot` and scoped tokens.

## Text, media and voice

Markdown (GFM) source is the stored form. The client renders it with `pkg/md`; the server only scans for mentions, and shared test cases keep both in agreement. Raw HTML is shown as text. Only `http` and `https` links open. Linked images and video load on click in a fixed-size box; video uses the system `ffmpeg` as a subprocess and falls back to a link. Attachments are in the protocol from v1, but upload comes later.

Emoji in messages, names, channels, reactions and notices are drawn with the Noto Emoji font embedded in the `hearth` binary; no font file is installed or loaded from disk. Noto Emoji is licensed under the SIL Open Font License 1.1, with the licence text in `assets/fonts/NotoEmoji-OFL.txt` and included in Linux packages.

Voice is encrypted between each person and the server, not end to end: the relay decrypts every packet and encrypts it again for each listener, so whoever runs the server can listen to calls. It does not decode or mix the sound. Every packet names its stream type and codec. The v1 codec is G.722 at 16 kHz; Opus is the first planned addition. ALSA is loaded at run time and is optional.

Game sharing is planned as its own session with per-person view, controller and keyboard/mouse grants, revocable by the host.

## End-to-end encryption

Every direct and group channel is sealed; community channels stay readable by the server. The encryption uses sender keys with a version byte so MLS can replace the method later.

Each device has an Ed25519 identity key, a signed X25519 agreement key and one-time X25519 keys. Private keys never leave the device. For each sealed channel, each sending device creates a sender key from a random chain key that steps forward with HKDF for each message, signed with Ed25519. It hands the key to each other device in an encrypted letter using X25519 with the agreement key and a one-time key, HKDF, and ChaCha20-Poly1305. Messages use ChaCha20-Poly1305 and are signed by the device. Associated data binds channel, thread, author, device, key ID and chain index, and for edits also the message ID. Reactions are encrypted too: `emoji` carries ciphertext and clients group after decrypting.

Channel `epoch` grows when members or their devices change, and the server refuses a sealed message with an old epoch (`StaleEpoch`). Senders create a new key at every epoch, after 500 messages, or after 7 days. New members cannot read earlier messages. A new device of the same person receives stored sender keys from one of that person's online devices, then reads history from the server's ciphertext. The client stores sender keys, not a message database. Losing every device loses the history; a recovery key comes later.

First use is accepted, both people can compare a safety number, and a new or changed device shows a notice in the conversation. The server still sees membership, group name, times, sizes, thread and quote IDs, and the mention list supplied by the sender. Server search, moderation by reading, link scanning and compliance export are not possible in sealed channels. A bot must be a member with its own keys. Calls in direct messages and groups are not in v1.

## Security status

Hearth is a prototype. The cryptography comes from Blood's `std.crypto` behind one internal interface and is tested with published vectors, but `std.crypto` is unaudited and is not for production use. End-to-end encryption is accepted for this prototype because of that limitation. The server can read community channels. In sealed channels the server can still see the metadata listed above. The client does not auto-fetch remote media; images and video load on click.

## Quick start

Requirements: Blood 0.0.25 and Clang 19 or newer (`lld` is used when installed).

```sh
export PATH="$HOME/.blood/toolchains/v0.0.25:$PATH"
export BLOOD_CC="$PWD/tools/cc"
```

Run the checks for the whole workspace, including comment scanning:

```sh
tools/check.sh
```

Run a targeted package test while working:

```sh
blood test pkg/wire
```

Build and measure:

```sh
tools/build.sh            # release builds into bin/<app>
tools/build.sh --dev      # dev builds into bin/<app>-dev
tools/measure.sh          # appends stripped size and build times to docs/MEASUREMENTS.md
tools/package-linux.sh    # release binaries and deployment files into bin/hearth-*.tar.gz
```

Deployment files are in `tools/`: `hearth.service` (systemd), `Dockerfile` (small Debian image; set `HEARTH_ALLOW_PLAIN=true` for a trusted network, or put it behind a proxy with `HEARTH_TRUSTED_PROXY`) and `Caddyfile.example` (reverse proxy). CI runs `tools/check.sh` from `.github/workflows/check.yml`.

## Try it on one machine

```sh
bin/hearthd --listen 127.0.0.1:8080 --data-dir ./hearth-data --name Home
bin/hearth ws://127.0.0.1:8080/gateway
```

The server prints an admin invite at its first start. Paste it in the window to create the first account.
