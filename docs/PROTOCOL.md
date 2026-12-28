# Hearth protocol: what the frames mean

Types are in `pkg/wire`. This file says how they behave. Server and client are both built against it.

## Order
- One WebSocket at `/gateway`, JSON text frames. The server handles everything on one thread and sends frames in the order things happened. On one connection, the frame that arrives later is always the newer truth. The client never compares versions: a newly received message, channel or mark replaces the old one.
- Every `Request` gets exactly one `Reply` or `Fault` with the same `n`. Nothing is acknowledged before it is saved.
- An action that changes something also produces an `Event` for everyone who may see it, including the connection that asked. The event may arrive before or after the reply. Clients match them by ID.

## Start
1. The server sends `Welcome`. The client answers with `Register`, `Login` or `Resume` within 10 s. Any other request first gives `Unauthenticated`.
2. `Register` and `Login` create a device login and answer `Session` with a new `token`. `Resume` with cursor 0 answers `Session` with an empty `token`.
3. `Resume` with a cursor answers `Done`, then replays the missed events in order, then sends live state again: `PresenceChanged` for everyone who is not offline, `VoiceSet` for everyone in voice, `LetterCame` for each waiting letter. On that `Done` the client clears presence, voice and typing.
4. When the log no longer reaches back to the cursor, the server sends `Reset` instead of `Done` to that request, and nothing more until the client sends `Resume` with cursor 0. `Reset` counts as the answer. The same happens when the events that would be replayed add up to more than 128 KiB.
5. Replay leaves out events the user may no longer see. If the user's own access grew or shrank meanwhile (joined, removed, roles or overwrites changed), the server answers `Reset`.

`cursor` is the highest `at` received. Events with `at` 0 are live only.

## Passwords and devices
- `ChangePassword { current, new, stop_bots = false }` is for a signed-in person account. The current password is checked on the password worker only, never on the chat thread. Attempts are limited like login, per account and address. The new password has the same 8 to 256 character rule as `Register`. Bot accounts and ticket-only accounts have no local password and are refused with `Forbidden`; the message says where their password or token is managed.
- Changing a password drops every other login of that account and closes those connections with 4001 except the requester's connection and login. It answers `PasswordChanged { bots }`, where `bots` is how many bot accounts that person owns (`accounts.owner_id`, set when the bot is created). When `stop_bots` is true, every owned bot's logins are dropped and its connections closed with 4001 in the same transaction as the password change. The new password hash, the dropped logins and the close list are committed in one transaction, so a crash leaves either the old password with its logins or the new password with only the requester. The requester keeps working and can sign in again with the new password.
- `hearthd reset-password NAME` is the server owner's command. It prints one code, stored only as a hash, that works once and expires after one hour. There is no email. `ResetPassword { name, code, new, stop_bots = false }` is signed out; it checks the name, code and new password, then does the same password, login and optional bot change as `ChangePassword`, answers `PasswordChanged { bots }`, and consumes the code in the same transaction. It keeps no login; the connection stays signed out only so it can send `StopBots`. A wrong, reused or expired code is refused with `Unauthenticated`, and expired codes are not hashed.
- `StopBots` is allowed on a signed-in connection or on the same connection that just completed `ResetPassword`. It drops every bot owned by that person, closes their connections with 4001, and answers `Done`; the signed-out reset connection keeps that permission only until it sends `StopBots` or disconnects.
- A password change or reset does not remove device key records or waiting letters. Devices remain listed and an existing login that was cut off must sign in again; signing in always creates a new device ID and a fresh keyring, so it needs the usual approval from an existing device and does not receive the old device's sender keys. Old sealed messages show as sent before this device was added, the new device cannot read encrypted history on its own, and letters addressed to an old device stay waiting for that old device ID rather than being delivered to the new one. Removing a device (`RemoveDevice`) immediately drops its logins and closes its connections with 4001, and removes its keys and waiting letters.
- Passwords and reset codes are never logged, returned in errors, written to client state files or shown in `Show` output. Temporary secrets are wiped after use on the password worker and on the command line.

## Messages
- `seq` is per channel and shared by the main timeline and all threads, so gaps in `seq` are normal.
- `History` without `after` gives the newest page before `before` (0 means the end); with `after`, the page following it. Always ascending. `more` says whether more exists in the asked direction.
- A page of a thread holds replies. The page that reaches the start of the thread (`more` false, no `after`) begins with the root message.
- `Send.nonce` is 16 random bytes as base64url, new for every message and kept for retries. The server remembers a user's nonces for 24 hours and answers a repeat with the first message. A client that lost its connection sends its unconfirmed messages again after `Session` or `Done`.
- `MessageChanged` carries the whole message after an edit, delete or reaction.
- A reply also produces `ThreadChanged` for the root.

## Unread
- `ReadMark` exists per user for a channel's main timeline (`thread` is none) and for each followed thread. `latest` is the newest `seq` in that timeline, `seq` the last one read, `mentions` the unread mentions of this user in it.
- Unread means `latest > seq`. The interface shows a dot for unread and a number for mentions, never a message count.
- `Session.reads` holds a mark for every main timeline the user can see and every followed thread.
- For each `MessageSent` the client updates its own marks: `latest` becomes the message's `seq`; `mentions` grows by one when the message mentions the user (or everyone) and is by someone else; the user's own message also moves `seq`. For a thread this happens only when a followed mark exists.
- A mention of everyone is a broadcast, kept separately from per-user marks (the newest 100 per timeline). A mark stored on the server counts direct mentions only; what the client receives in `Session.reads`, `ReadMoved` and `ThreadList` also adds broadcasts above the mark by someone else. In a thread a broadcast counts only for its followers and makes nobody follow it.
- An edit that adds or removes an everyone mention, or a delete, adds or drops the broadcast. Online clients learn it from `MessageChanged`.
- Starting a thread by replying, replying, or being mentioned in a thread makes the user follow it. The server then sends that user `ReadMoved` with the new mark. `ReadMoved` always replaces the client's mark, and it goes to all devices of the user.
- `MarkRead` never moves backwards.

## Sealed channels
- `Direct` and `Group` channels are always sealed, whatever their `privacy` field says. A channel update never opens one, and a client refuses content for a channel it does not know rather than treating it as open.
- `Send` and `Edit` need `sealed`, an empty `body` and the channel's current `epoch`; otherwise `BadRequest` or `StaleEpoch`. In open channels `sealed` must be empty. A sealed `React` carries ciphertext in `emoji` and the server refuses a plain one.
- One gate guards every outgoing frame: a plain `Send`, `Edit` or `React` for a sealed channel cannot be queued. The window's edits and reactions use the sealing path; `Client.ask` refuses them.
- Edits and reactions choose the message's own thread for the associated data, even when the caller passed the channel's main key.
- A sealed channel ID is remembered per server on disk, so a reset, reconnect, restart or a later `ChannelSet`/`Session` that reports the channel as open, community-owned or another kind cannot reopen it. If the sealed set cannot be read or written, sealed sending fails instead of guessing; changing a channel kind clears its old timelines. One model decision (`channel_is_sealed`) is used by send, edit, reaction, retry, opening and drawing.
- Direct channels pin their first two members in the keyring: a third member, a community owner or a relabelled channel cannot receive a sender key or keep a verified mark. Group member additions are recorded and reported once as a group contact notice.
- The server's body, quote, mentions, sent time and reaction emoji are never shown for a sealed channel. Only successfully opened content is shown. It is held with a key covering message ID, channel, thread, author, device, edit state and ciphertext; changing any of them reopens the message or marks it unreadable. Quote, mentions and sent time come from the sealed note, and edits keep the note's quote.
- Reaction results are cached per message, user and ciphertext. Every listed user is checked; a reaction that does not open is not shown. Taking back a reaction reuses the stored ciphertext because the server matches the emoji string.
- Reaction ciphertext sent by this device is stored in the keyring so taking a reaction back works after a restart. A reaction whose key arrives later is opened when the key arrives. The server's sent time and quote are cleared on incoming sealed messages; the shown time and quote come only from the opened sealed note, and a real stored time is kept for deciding whether a message predates this device.
- Incoming sealed messages, including `ThreadList` roots and history pages, pass through one sanitizer before storage or display. Duplicate message IDs at a different sequence, sender-key messages whose index and sequence disagree with the remembered progress, and edits that try to replace ciphertext or author/device/state are refused or marked unreadable rather than shown.
- After `StaleEpoch` the client fetches devices, makes and hands out a new sender key, encrypts the same message again and sends it with the same nonce. Failed sealed sends stay in the channel queue for retry and reconnect without duplicates.
- `ChannelSet` announces a new epoch. `DevicesChanged` tells everyone who shares a sealed channel with that user to fetch their devices again.
- A `Session` answer starts a new login only for the client's own pending `Register`, `Login` or `Enter`; any other token in a `Session` answer is ignored. A new login moves the old key file aside instead of erasing it. `published_upto` advances only when the server confirms `PublishKeys` with `Done`.
- Letters stay on the server until `AckLetters`, and the client acknowledges only after the content is saved. A processed letter that returns in `Session.letters` is acknowledged again. A letter from a device the server removed uses the keyring's known device; one whose sender is gone is acknowledged. The server caps waiting letters per sender.
- `PostLetters` may answer `Letters { skipped }` when a device has no room or a per-sender cap is full; the client keeps those letters in its pending share and retries them, acknowledging only confirmed deliveries. A missing one-time key asks the sending device for a resend request; `AnswerResend` is only answered for an approved, non-removed device that is a current member according to stored direct pairs/group member sets, at most once per 60 seconds. A sender-start record preserves the original chain and index without growing one record per message.
- Two programs on one state directory take an exclusive lock per server folder and never remove the lock file; the second reports what to do (`--state`).
- Switching servers releases the old server lock before taking the destination lock; the window refuses to connect when the destination is locked and reports why. The CLI notices are printed as `DeviceNotice` JSON lines and acknowledged one device at a time or for a person.
- Another client that wrote the key file is noticed through a store revision counter; the keyring reloads only when that revision changes rather than reading and parsing the whole key file on every message. The lock keeps real processes from writing the same server folder at once.
- A storage failure drops the in-memory keyring and reopens it from disk. The safety number is always computed from the keys in use, not from the server's device list.
- Device notices stay on disk and return after a restart until the window or CLI acknowledges them, one device at a time, all together, or all for one person. New devices show a short comparison code derived from the device ID and keys on the old device's notice, in the new device's devices screen, in the code field of CLI user output on login/register, and in CLI trust output; the CLI prints device notices on standard error as JSON lines and acknowledges them as soon as frames deliver them.
- Device key file writes are bounded in names and sizes; a corrupt or unreadable key file defers letters without acknowledging them, and a storage failure drops the keyring so it is reopened from disk. Slightly inconsistent key answers keep valid partial data. Duplicate local identities or keys are refused.
- A device's identity and agreement keys never change under the same device ID: a new installation signs in as a new device. The server refuses `PublishKeys` with a different identity for an existing device, and a saved session whose key file is missing, damaged or belongs to another device requires a new login instead of creating new keys for the old device.
- A different key served for a known device is refused as a sign of a dishonest or damaged server. The old key stays for opening messages sent under it, the window explains the warning, and it offers no accept for that key. New devices keep the normal accept flow, and `Client.accept` takes the exact device and identity shown.
- A hand-over reports completion only after the server confirms every letter carrying the keys. A failed hand-over is reported to the caller and can be repeated for an approved device.
- A hand-over with any refused part reports failure and suppresses completion even if another part is accepted; the CLI fails unless every part is confirmed. An unapproved own device cannot plant keys for another person's device. Verification stores the exact safety number that was shown on the safety screen.

## Limits and faults
- `RateLimited` carries `retry_ms`. `NotFound` is also the answer for things the user may not see, so that their existence does not leak. `Forbidden` is for things the user can see but not do.
- A frame that is not valid JSON or too large closes the connection.

## Added while building
- The author of a root message follows its thread from the first reply on.
- Joining a community starts every main timeline the newcomer can see as read.
- `Edit` needs the same right as `Send` in that place, so a timed-out person cannot edit. Deleting one's own message is always possible.
- `CreateChannel.private` makes a channel that only its maker sees until they let others in.
- `OpenDirect` needs a shared community with every person, unless the direct channel already exists.
- `AckLetters` ignores letters that are already gone, so it can be repeated. Letters are never in the event log; waiting ones are sent on resume.

## Large communities
Nothing the server sends on its own may grow with the number of members. One rule for every size, so small servers test what large ones use.

- A `Community` carries `member_count` and `me` (the reader's own `Member`), never the member list. Permissions on the client need only `me`.
- `Session.users` holds the reader, the people in their direct chats and groups, and those in voice channels they see. Nobody else.
- `Members { community, search, after }` answers `Members { members, users, more }`: at most 100, ordered by name, `search` matches the start of name or display name, limited like `History`. The member list, the @ list and the access dialog use it.
- Every answer or event that shows people the reader may not know carries them: `History`, `Threads` and `Search` have `users`; `MessageSent` has `author`. A client that still meets an unknown ID asks `GetUsers { users }` (at most 100) once. The answer leaves out people who share no community and no direct chat with the reader. A past author's current display name may be shown, but their presence is `Offline` unless the reader shares a community or direct chat with them. Logged events never carry live presence.
- Joining: the newcomer gets `CommunityAdded` with the light `Community`. The others get `MemberCount { community, count }`, live only and at most once every 5 s per community; the final count is sent when the window ends. `MemberSet` goes only to the member it is about. A page of members is a picture of its moment; the client asks again when it is opened.
- Presence is sent for people in the reader's direct chats and groups, and for communities of up to 200 members. `Members` and `GetUsers` answers carry the presence of that moment. Crossing 200 members sends no burst: the client clears presence it can no longer get updates for (anyone outside its directs and its communities of at most 200). When a community shrinks to 200 or fewer, presence arrives with the next `Members` page, `GetUsers` answer or change.
- The event log stores references, not copies: `CommunityAdded` is stored as its ID and filled in when it is sent again.
