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
- [Forward](research/53-forward-delivery.md) creates an independent top-level copy on the current server. The sender [confirms the audience](research/56-sharing-ui.md), which may include people who cannot see the original. A private message may be forwarded to a community channel (owner decision, 2026-12-29). The dialog warns that this copy is not encrypted and that the server can read it. In a sealed destination, encrypt both body and forwarded label using the ordinary recipient checks and group omission notices. Preserve the body without notifying mentions again.
- Copy link shares only a reference. The [source server checks access](research/54-message-lookup.md) for each reader. [Across a fleet](research/55-message-link-identity.md), use the same hub account on two existing connections. A preview sends only the original message location in its lookup; the excerpt stays on the reader’s device and never loads media or visits an external site.

## Moving between conversations
- Choosing a conversation closes open dialogs and puts the keyboard in its message box. Browsing communities and servers leaves the keyboard where it is.
- An answer from the server may open the conversation it was asked for. It never closes a dialog the person opened since, or takes the keyboard from it. It moves the keyboard to the new conversation only when the message box on screen has the keyboard while empty and not composing, or when the answer completes the dialog that asked for it. Otherwise the keyboard stays where it is, or nowhere if that message box is gone, and the person's draft stays where they wrote it.
- Opening a thread keeps the reader's place in its channel. A channel covered by a thread is not marked read.
- In a narrow window a thread replaces its channel: the channel is not drawn, takes no text and holds no selection. Closing a dialog returns the keyboard to a message box that is on screen, so a reply cannot reach a conversation the person does not see.
- An image preview sends to the conversation it was opened for, even if another one has opened since. It names that conversation. If the conversation is gone, the preview stays open and says so.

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
- Dragging selects displayed text within one message and one selection exists in the whole window. Copying takes the visible text without Markdown symbols, with table cells separated by tabs and rows by new lines; text wraps do not add newlines. The message box keeps its own selection and Ctrl+C. New messages, other edits and older history leave a selection in place; editing or deleting the selected message clears it. Deleted, locked and still encrypted messages never expose hidden text through copy. Selection is ephemeral local UI state; it does not change the protocol or storage.
- Raw HTML is shown as text. Only `http` and `https` links open. Linked images and video load on click, in a fixed-size box.
- Video uses the system `ffmpeg` as a subprocess, falling back to a link.
- Messages can carry attachments in the protocol from v1; upload comes later.
- Pasting an image uses the same preview and send path as the plus button. When the clipboard has non-empty text, text wins. Clipboard contents are untrusted: a read is capped at 64 MiB, and every Windows DIB header field is checked before it is used. A media worker reads the image, one at a time, so a slow or silent clipboard owner cannot freeze the window. On X11 it gives up after 2 seconds of silence or 5 seconds in total.
- Image paste on Linux uses X11. In a Wayland session it works only when the desktop shares copied images with XWayland apps; the plus button always works. Blood 0.0.25 reads only text on Wayland and does not expose its `wl_display`. Capturing the display by replacing `wl_display_connect` was tried and rejected: it also catches connections made by other libraries, and a mistake on the shared connection ends the app.
- Small images (profile photos, community photos and custom reactions) share one store keyed by the SHA-256 of their bytes. Frames carry only the hash, so a page of members with photos stays under 64 KiB. The client crops to a square of at most 256 px and encodes under 32 KiB. The server checks the container and the header but never decodes pixels, because decoding a stranger's file is work and risk it does not need.
- Images live in the same SQLite file as messages, on a 1 GB volume, so all images together are capped at 64 MiB and each person at 4 MiB. Every image counts as at least 4 KiB, which also bounds the number of rows. A full image store refuses new images and never blocks messages.
- An upload gives its uploader the use of that image for one hour. After that, only a reference (a person's or community's photo) keeps an image and decides who may see it. Uploading the same bytes again starts a new hour, so cleanup cannot remove an image between its upload and `SetProfile` or `UpdateCommunity`. Choosing a hash you may not see answers the same as a missing one.
- Loading photos has its own rate limit, so opening a busy community cannot use up the allowance for sending messages.
- The window asks only for photos it draws, four at a time. The window host has 256 image slots for everything, so photos (profile and community) use at most 64. A photo without a slot shows the initial and gets a slot again when it is drawn.
- The system file dialog serves several features. Each request carries a purpose, and the answer goes only to that purpose, so a photo chosen for a profile can never open the message preview or a community's photo dialog.

## Custom reactions
- A community can define up to 50 custom reactions, each a slug name and an image hash in the shared small-image store. Anyone with `MANAGE_COMMUNITY` can add or remove them; members with `REACT` can use them in that community's open channels.
- A reaction is identified by its display token and, when custom, the image hash. Built-in reactions keep their old wire form. Open-channel custom reactions use `:name:` as `emoji` so older clients show a readable chip; new clients also send the image hash so a recreated name with a new image stays distinct.
- Removing a definition removes it from the library and the picker, but messages keep the reactions they have, with their image. People can still join or take back a reaction that is already on a message, so a chip never stops answering a click. An image stays in the store until no definition and no message uses it.
- Choosing an image for a reaction follows the rule for profile photos: the person must be allowed to see it, and a hidden image and a missing one get the same answer.
- Private chats take emoji only. Custom reactions belong to one community, and loading an image by its hash would tell the server which reaction was used. A reader shows any other sealed reaction as plain text and never loads an image for it.

## Color emoji
- Messages, quotes, code, reactions and the reaction picker draw Twemoji 72×72 PNGs embedded in the desktop binary, because Blood's text stack rasterizes only single-color coverage masks. Twemoji artwork is CC BY 4.0, attributed in the repository, release packages and the app's Profile screen.
- The artwork adds 4.4 MB to the desktop program, which is now 15.6 MB. We keep the original PNGs. Sharing compression across groups of 16 saved 0.7 MB, and 48 px images reduced to 64 colours saved 0.8 MB but lost detail. Compressing the whole set with xz saved 1.8 MB but would unpack 25 MB before the first emoji.
- Emoji drawn at 36 device pixels or less use a filtered half-size copy, because Blood samples images without mipmaps and shrinking 72 px artwork directly looks jagged.
- Emoji images live in a per-window cache of at most 128. A new emoji evicts the least recently used one that the current frame has not drawn. When no slot is free, the single-color Noto Emoji font draws the glyph. Text stays UTF-8, so wrapping, row heights, copying and accessibility labels do not depend on the images.
- Blood gives each window 256 image slots: 128 for emoji, 48 for chat images, 64 for profile and community photos and 16 for shared screens, camera tiles and the camera preview. Loading another chat image unloads the one shown least recently.

## Voice and streams
- Voice is encrypted between each person and the server, not end to end: the relay decrypts every packet and encrypts it again for each listener, so whoever runs the server can listen to calls. It does not decode or mix the sound. End-to-end calls come later. Every packet names its stream type and codec.
- [Voice processing](research/52-voice-processing.md): Opus at 48 kHz mono, 20 ms per packet, over the existing UDP relay. All callers must upgrade together. The desktop app links libopus and RNNoise statically. ALSA is loaded at run time and optional.
- Muting everyone else is local and silences only the call output mix. It leaves microphones, deafen and per-person volumes untouched, survives an automatic reconnect of the same call, resets when leaving, joining another call or ending the call for good, and is never sent to the server.
- Level speech at the microphone, apply the user's microphone volume, then limit peaks before encoding. RNNoise starts on because fans and typing are common in calls. It stays optional because it adds about 20 ms and can remove sustained tones such as music. A saved choice wins over the default. Keep speech processing out of game and system audio.
- [Live screens and cameras](research/57-live-screens.md) use VP8 over the same encrypted UDP relay. A voice channel allows four video publications in total, screens and cameras together, at most one screen and one camera per member with Speak permission; stopping one leaves the other. Muting a microphone does not stop either. Stop on loss of permission or connection; a camera that was live before an automatic media reconnect may resume in the same call, while a preview or unconfirmed request needs a fresh choice. The camera never opens by itself: it opens only for a preview the person started or a confirmed live publication, and closes when the preview is cancelled, the camera is turned off, the call ends or fails, the person joins another call, the window closes or the server refuses. Cameras are read directly through V4L2 on Linux and Media Foundation on Windows. Voice quality comes before video: audio is sent first each tick, video frames are bounded so stale ones drop, and the relay limits audio, screen and camera packets separately, so four videos cost a channel no more than four screens did. Closing the device wins over keeping the picture: a camera that sends nothing for ten seconds counts as failed. A saved camera choice names the device itself, not its position in the list, so a resume cannot open a different camera. The synthetic test camera exists only in test builds, like the update fixture. The operator can see shared video. Revisit WebRTC for a browser client, adaptive forwarding or large webcam grids.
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
- For each sealed channel, each sending device makes a sender key: a random chain key that steps forward with HKDF for every message, plus its Ed25519 signature. It hands the key to eligible devices through encrypted letters (X25519, HKDF, ChaCha20-Poly1305). A claimed one-time key is used when available; resend and later hand-over letters use the agreement key without a one-time key.
- Messages: ChaCha20-Poly1305, signed by the device. Associated data binds channel, thread, author, device, key ID and chain index, and for edits the message ID, so the server cannot move or replay text.
- Channel `epoch` grows when members or their devices change. The server refuses a sealed message with an old epoch (`StaleEpoch`), so a removed person never receives a usable key. Senders make a new key at every epoch, and also after 500 messages or 7 days.
- New members do not receive earlier sender starts. On the old device, compare the new device’s code and choose **Approve and send history** (`trust DEVICE CODE`). On the new device, compare the old device’s code and choose **Confirm and receive history** (`confirm-device DEVICE CODE`). Each device makes its own local decision. To make the new device’s messages readable on the old device, choose **Send history back** separately or run `trust DEVICE CODE` on the new device. A transfer sends retained receiver keys, not a device directory. A missing historical signer's public record can still prevent opening.
- The client stores sender keys, not a message database. Someone who steals an unlocked device can read what it could read, as with any messenger that keeps history. Losing every device loses the history. A recovery key comes later.
- First contact accepts the first valid list. Both people can compare a safety number. After that, contacts accept a new device through a forward vouch chain or by checking and accepting the exact replacement. A changed key under the same device ID is refused; the old public key stays available for history. A direct chat waits until the other person has an eligible active device. A private group with other members can send as long as at least one of them has an eligible device. The window names the people without one, and the CLI reports their IDs in a `group_no_confirmed_device` notice on stderr. Omitted devices get no keys for that send. Mailbox capacity affects when a device that already qualifies receives its keys.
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
- Sealed channel IDs are remembered per server address and account; a channel ever seen as direct, group or explicitly sealed does not reopen as plain text after a reset, restart, removal/recreation or kind change. Unreadable sealed state prevents sending.
- An old record without an owner is assigned only if the folder identifies exactly one account. If ownership is unclear, Hearth keeps the file and stops sign-in.
- Remembered members are checked for every key hand-out. Group additions are durable and dismissible by channel and member, separately from device and mailbox notices. Device codes have at least 80 bits over the user ID, device ID and both public keys, shown in groups of five digits.
- The first full-mailbox refusal records delayed delivery. The sender can keep using the same start for the same entitled devices. It probes that mailbox independently with a real page, starting after 30 seconds and backing off to one hour after repeated full replies. A page carries up to 101 starts; matching acceptance settles only that page. Acknowledgements are sent after durable processing and retried by the recipient when limited.
- The key file is only re-read when another writer changed it (tracked by a store revision), keeping per-message work independent of key file history size; size and name bounds keep hostile records from breaking the file.

### One cipher
ChaCha20-Poly1305 everywhere: messages, letters and voice. `std.crypto` can open it without allocating, which it cannot do for AES-GCM, and it runs in constant time without special hardware. Hearth never contains its own cipher code; `pkg/vault` only calls `std.crypto`.

### Mentions
The sender's client lists the mentioned IDs, because it already parses the message. For open channels the server keeps only those whose `<@ID>` token is in the text and who may see the channel. `<@everyone>` is claimed with the community's own ID and needs `MENTION_ALL`. The server does not parse Markdown.

### Third-round design

The third review showed that some rules were wrong by design, not only in code. These are the new rules.

- **Vouching.** A person's new device is vouched for by one of their devices: approving it on the old device signs a statement (user, new device ID, new identity key, new agreement key) with the old device's identity key, and the server stores and serves it with the device record. Another person's client gives keys to a new device only if a device it already trusts for that person vouched for it, directly or through a chain. Honest additions then need nothing from contacts.
- **A device nobody vouched for waits.** Contacts keep sending to the person's trusted devices and give the waiting device nothing: no new keys, no old keys. The conversation says so. If the person lost every device, the contact can accept the new one after comparing the safety number; that is the only other way in. Messages from a waiting device are shown with a clear "not confirmed" mark and never under a verified mark.
- **Removal revokes key trust and preserves the history label.** While a device is removed, the window and CLI use its last recorded trust for the confirmation label. This record never authorizes keys, resends, vouching or approval. If the same device returns, it needs a new explicit code check; an old vouch cannot restore trust. Hearth keeps the public key and the history it could already read.
- **First contact** still accepts the devices the server lists the first time, because nothing better is known. The safety number is what checks this. All later changes follow the two rules above.
- **Local account and device state.** The client matches the sign-in reply to the selected account, address and outstanding request before saving it. One device token is active per address; each account retains its known public keys, decisions, members, pending notices, sealed IDs and comparisons. Reconnect resumes the same device. A fresh login makes new device keys. A badge requires the exact current comparison; previous numbers remain available for rechecking. Signing out removes that server device. Expired tokens and old mailboxes do not transfer to a new ID.
- **Migration and loss.** `session.json` is the activation point for the scoped account book. A matched legacy `keys.log` and `verified.json` become `accounts/USER_ID/DEVICE_ID/keys.log` and `accounts/USER_ID/verified.json`; the original key and verification files are retained. `sealed.json` carries the per-account sets, and `migration.json` tracks an unfinished initial migration. `--start-fresh USER_ID` can replace missing device keys or rebuild a lost, damaged or legacy-overwritten `session.json` from an existing account folder after the account ID is confirmed. Hearth sets the replaced session file aside as `session.json.old` (with a numeric suffix when needed). Each account whose binding was lost needs its own explicit recovery. Corrupt key files, ambiguous key history and mismatched accounts still stop sign-in. If the whole directory is lost, the client has no evidence of prior use. If you lost your only device, ask your contacts to check your new code with you. Earlier messages may be unavailable.
- **Device comparison code.** At least 80 bits, over user ID, device ID and both public keys, in groups that are easy to read aloud. No short codes: a six-digit code can be searched in seconds.
- **Device approval in the window.** The first action opens a comparison with both codes. A separate button confirms the displayed device and action. Hearth rechecks the account, device and code before accepting it.
- **One record of remembered members** for every sealed channel, direct or group, checked for every key hand-out whatever kind or privacy the server reports. A person added to a group is announced independently in each affected group in the window and on the command line.
- **The request decides, not the answer.** A message in an answer or event is used only if its channel and thread match what was asked for or the place it is stored; whether it must be sealed is decided by the place where it will be shown.
- **Order and edits.** A note carries its original device's order in its own channel and thread, across keys, epochs and restarts. Gaps are allowed. A sealed edit names the actual signer, while a trusted same-account editor can attest to the original device and order inside the encrypted note. An edit cannot move the original observation. A disagreement leaves authenticated text readable, marks each affected row **Order uncertain**, and shows one explanation per pane. A restored backup can produce the same disagreement as rearrangement. The window does not infer which happened. The client retains up to 200,000 observations per key file. Ordering across devices and messages withheld by the server is outside this check. CLI `read` writes JSON rows to stdout and notices to stderr: `device_confirmed: false` means **Not confirmed** and `order_confirmed: false` means **Order uncertain**.
- **Recovery limits.** A resend needs an original grant and current authorization, including explicit approval for own recipients. The client retains at most 2,048 starts and 65,536 original device grants, with at least 60 seconds between generic requests and between replies to the same peer. Missing evidence, lost keys, revoked access, expired records and unavailable devices can leave history unreadable. Recovery needs running clients. Own history that arrives early is held durably while within the 512-letter/6 MiB limit; approval can release it later. Hand-over reports that the server accepted every letter, without certifying that the recipient opened them.
- **Queued actions.** A server rate limit pauses the current private head until its `retry_ms` expires. The channel keeps action order and send nonces through an ordinary same-device reconnect; other channels can continue. Process exit ends the queue. If this device cannot encrypt a message, the message stays first in its conversation until the person tries again, so later messages keep their order. An edit or reaction that cannot be encrypted fails with a notice and leaves the queue, because it has no row to retry from and nothing was sent. The same applies when this device cannot save an answer to a key request. Letters the server already accepted are remembered in memory, so trying again does not post them twice. One action asks for keys at most eight times before it fails; a server event, a reconnect or a person trying again starts a new count. A blocked action stops listening to its open key requests and asks again when it is unblocked. An answer to a key request only affects the action that asked. If the server answers a private message without a valid confirmation, the message waits for the person to try again with the same send nonce, which the server uses to store it once. If the server answers an edit or reaction without a valid confirmation, the action leaves the queue with a notice to check the conversation, because the change may have been made. An open letter post belongs to its conversation until it is answered or the connection ends. The next action there, or a retry, first waits for it and only then asks for the roster. A rate limit pauses the whole conversation, also when the action that asked has already failed. At most 64 conversations can hold a key share that is not yet used. When all are taken and no other conversation is sending, a new action fails with that reason instead of waiting. The client decides this after every conversation has had its turn. The key file is reopened when the next action needs it. A sent edit or reaction whose reply is lost is ambiguous and must be checked in the conversation before trying again.

## What encryption does not protect against
- The server supplies members and device lists; it can misrepresent first contact. After first contact a new contact device needs a trusted forward vouch or an explicit code check. Waiting devices receive no keys and their readable messages can be marked **Not confirmed**.
- Use a server that records the actual edit signer and upgraded readers for cross-device edits. Older readers ignore the encrypted original-device field and can attribute the order to the editor. Already mislabelled edits cannot be repaired by guessing a key. Legacy notes without an order have no counter to compare.
- The server can hold back messages, or show an older version of an edited message, so two people may see a different past.
- Replays are recognised only for the last 20,000 opened messages; a very old message played again as new can be accepted after that.
- Hand-over letters after the first have no one-time key, so a later leak of the agreement key can expose those later letters if the server kept them.
