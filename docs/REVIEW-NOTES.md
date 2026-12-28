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

## Encryption review (second round open, being fixed on branch r2)
Until these are closed, direct chats and groups are not protected against the server operator.
- The server can present a direct chat as an open channel after a reset, so the client sends plain text.
- The server can place forged plain text in a direct chat, and in the thread list.
- A silently added third member can read a direct chat that still shows as verified.
- Messages queued offline are lost when the server answers a reconnect with `Reset`.
- Thirteen smaller findings: key file, letters, retries, hand-over, order, reactions, quotes, notices, lock.

## Later
- `wire.Community.members` is engine-only and left out of JSON. Move it to an engine type so it can never be sent by accident.
- A password change signs out every other device, but not the bots the account made. Offer to stop those too, because someone who had the account could have made one.
