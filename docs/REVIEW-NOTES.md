# Notes for reviewers

- `voice.mix` applies `tanh` to every sample, so a single quiet speaker is changed too. It should be linear below a knee near full scale.
- `pkg/text`: many redundant `u64` suffixes, and `scan` runs twice when both mention functions are called. One function returning both would do.
- `pkg/config` is too big for what it does:
  - Settings are named in three separate tables. Use one table that gives the file key, and derive the environment name and flag from it.
  - Drop the alternative flag spellings. One spelling per setting.
  - Drop `limits.upload_bytes`: uploads are not in v1. `limits.message_bytes` must not exceed `wire.MAX_FRAME`; drop it too unless something uses it.
  - Default `data_dir` is `/var/lib/hearth`, which fails for a normal user. "Runs with no file at all" needs `./hearth-data`; the systemd unit sets the system path.
  - `hub_token` appears in `Show` output and is visible in the process list as a flag. Accept it only from the file and the environment, and wrap it in `std.Redacted` or keep it out of `Show`.
- `tools/Dockerfile` builds and starts, and exposes the UDP media port, but a voice call was not tested in a container.
- `tools/Dockerfile` and CI pipe an install script from a moving branch into a shell. Pin it to a release.
- `vault` and `sender`: helper functions that only copy byte arrays may have a std equivalent.
- `pkg/timeline`: `remove` rebuilds everything, so dropping old rows one by one at the 20,000 row cap is quadratic. The client needs one call that drops a run of rows from either end.
- `store_sql/accounts.blood`: presence is live state and should not be stored. Loops index with `rows[index]` where `for row in rows` would do, and values are cloned before binding without need.
- `store.Log`: the position must never be reused after the log is trimmed to empty. Check in package 18.
- `pkg/video`: starts ffmpeg with `-version` and then ffprobe before every use; one missing-program error from the real call is enough. A Player offers each operation twice (free function and method). ffmpeg itself may follow a URL to a private address.

## Encryption review (second round fixes on branch r2)
These notes describe branch r2. The current private-chat rules in [DECISIONS.md](DECISIONS.md) and [PROTOCOL.md](PROTOCOL.md) supersede the earlier order, comparison-code, hand-over and delivery behavior. There has been no new external audit.
- A channel once known sealed stays sealed across disconnects, resets, restarts, channel removal/recreation and kind changes. The sealed IDs are kept on disk; a missing or unwritable file refuses sealed sending. One model rule decides whether a channel is sealed for sending, receiving, retrying, drawing and thread roots.
- Incoming sealed messages, thread roots and history pages are sanitized. Duplicate IDs at another sequence are refused. Current clients keep authenticated reordered text readable and mark affected rows; quotes come from the sealed note.
- Direct chats remember their first two members. Group additions are now scoped and dismissed per channel and member, separately from device and mailbox notices.
- Offline sealed sends survive a server Reset and a later Session; channels the next Session omits fail and keep their text instead of disappearing silently.
- Smaller fixes: bounded device names and deferred letters, unreadable/corrupt key files defer letters instead of acknowledging them, oversized sealed frames and full-disk failures recover, skipped letter devices are returned to the client and retried, resend requests only answer approved current members of remembered channels (rate limited), hand-over completion waits for every letter, reactions keep their stored ciphertext across restarts, the safety number stored by verification is the exact number shown, and a server switch releases the old lock and refuses a locked destination.
- Current device notices use a grouped comparison code of at least 80 bits. Every own-device hand-over requires a separate local check on each device.

The server still supplies members and device lists and can hold back messages or serve an older edit. Waiting devices receive no keys. Later hand-over and resend letters lack a one-time key, and very old replays can fall out of the 20,000-claim window.

## Later
- `wire.Community.members` is engine-only and left out of JSON. Move it to an engine type so it can never be sent by accident.
