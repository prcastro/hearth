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

## Encryption review (closed on branch r2)
The direct-chat and group findings are closed and guarded by the tests in `pkg/client/r4_tests.blood`, `pkg/client/r4b_tests.blood`, `pkg/client/hostile_tests.blood`, `pkg/client/client_tests.blood`, `pkg/keyring/r4_tests.blood`, `pkg/chat/messages_tests.blood` and `tools/prove-window.sh`.
What remains is the threat model itself: the server chooses members and devices, may hold back messages or serve an older edit, and very old replays can fall out of the 20,000 claim window. A changed key for an existing device is now refused with a clear warning and no accept, old keys stay for history, and missing or mismatched key files force a fresh login as a new device. Those limits are recorded in `docs/DECISIONS.md`.

## Later
- `wire.Community.members` is engine-only and left out of JSON. Move it to an engine type so it can never be sent by accident.
- A password change signs out every other device, but not the bots the account made. Offer to stop those too, because someone who had the account could have made one.
