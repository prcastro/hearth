# Notes for reviewers

- `voice.mix` applies `tanh` to every sample, so a single quiet speaker is changed too. It should be linear below a knee near full scale.
- `pkg/text`: many redundant `u64` suffixes, and `scan` runs twice when both mention functions are called. One function returning both would do.
- `pkg/config` is too big for what it does:
  - Settings are named in three separate tables. Use one table that gives the file key, and derive the environment name and flag from it.
  - Drop the alternative flag spellings. One spelling per setting.
  - Drop `limits.upload_bytes`: uploads are not in v1. `limits.message_bytes` must not exceed `wire.MAX_FRAME`; drop it too unless something uses it.
  - Default `data_dir` is `/var/lib/hearth`, which fails for a normal user. "Runs with no file at all" needs `./hearth-data`; the systemd unit sets the system path.
  - `hub_token` appears in `Show` output and is visible in the process list as a flag. Accept it only from the file and the environment, and wrap it in `std.Redacted` or keep it out of `Show`.
- `tools/Dockerfile` cannot work as written:
  - it listens on 0.0.0.0 without `allow_plain` or a trusted proxy, which the server refuses;
  - a non-root user cannot write the root-owned `/data` volume in a scratch image;
  - `build.sh` also builds the desktop client, which needs wgpu;
  - the UDP media port is not exposed.
- `tools/Dockerfile` and CI pipe an install script from a moving branch into a shell. Pin it to a release.
- `vault` and `sender`: helper functions that only copy byte arrays may have a std equivalent.
- `pkg/timeline`: `remove` rebuilds everything, so dropping old rows one by one at the 20,000 row cap is quadratic. The client needs one call that drops a run of rows from either end.
- `store_sql/accounts.blood`: presence is live state and should not be stored. Loops index with `rows[index]` where `for row in rows` would do, and values are cloned before binding without need.
- `store.Log`: the position must never be reused after the log is trimmed to empty. Check in package 18.
- `pkg/video`: starts ffmpeg with `-version` and then ffprobe before every use; one missing-program error from the real call is enough. A Player offers each operation twice (free function and method). ffmpeg itself may follow a URL to a private address.

## Encryption review (second round fixes on branch r2)
These findings are fixed and covered by regression tests on branch r2, without claiming a new external audit:
- A channel once known sealed stays sealed across disconnects, resets, restarts, channel removal/recreation and kind changes. The sealed IDs are kept on disk; a missing or unwritable file refuses sealed sending. One model rule decides whether a channel is sealed for sending, receiving, retrying, drawing and thread roots.
- Incoming sealed messages, thread roots and history pages are sanitized before they enter a timeline or root list. Duplicate message IDs at another sequence are refused, a reordered sender-key message is refused, and quoted or quoted-edited content comes from the sealed note.
- Direct chats remember their first two members: adding a third member, changing the channel into an open/community channel, or changing its kind does not let a key go to that member or keep the chat marked verified. Group member additions are remembered, reported once and shown as a contact notice until dismissed; changed-key warnings are kept when another new device is accepted.
- Offline sealed sends survive a server Reset and a later Session; channels the next Session omits fail and keep their text instead of disappearing silently.
- Smaller fixes: bounded device names and deferred letters, unreadable/corrupt key files defer letters instead of acknowledging them, oversized sealed frames and full-disk failures recover, skipped letter devices are returned to the client and retried, resend requests only answer approved current members of remembered channels (rate limited), hand-over completion waits for every letter, reactions keep their stored ciphertext across restarts, the safety number stored by verification is the exact number shown, and a server switch releases the old lock and refuses a locked destination.
- Device notices now carry a short comparison code derived from the device id and keys, shown on the old device's own-device notice, in the new device's devices screen, and by the CLI on login/register/trust; the CLI prints and acknowledges notices as frames arrive.

The remaining protection limits are recorded in `docs/DECISIONS.md`: the server still chooses members and devices, may hold back messages or serve an older edit, a new device receives new messages while its notice waits for checking, hand-over letters after the first lack a one-time key, and very old replays can fall out of the 20,000 claim window.

## Later
- `wire.Community.members` is engine-only and left out of JSON. Move it to an engine type so it can never be sent by accident.
- A password change signs out every other device, but not the bots the account made. Offer to stop those too, because someone who had the account could have made one.
