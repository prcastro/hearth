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
- `Send` and `Edit` need `sealed`, an empty `body` and the channel's current `epoch`; otherwise `BadRequest` or `StaleEpoch`. In open channels `sealed` must be empty.
- After `StaleEpoch` the client fetches devices, makes and hands out a new sender key, encrypts the same message again and sends it with the same nonce.
- `ChannelSet` announces a new epoch. `DevicesChanged` tells everyone who shares a sealed channel with that user to fetch their devices again.
- Letters stay on the server until `AckLetters`. The client acknowledges only after the content is saved.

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
