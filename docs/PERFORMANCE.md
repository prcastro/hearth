# Performance

Machine: 16-core arm64 Neoverse-V2, 30 GiB RAM, Ubuntu 24.04, kernel 7.0.0, loopback networking,
`ulimit -n 1048576`. Other agents shared the host; load average is recorded per run. Binaries were
release builds with `BLOOD_CC=$PWD/tools/cc`:

```sh
tools/audio-libs.sh linux
blood build hearthd.main --release -o bin/hearthd
blood build hearth_cli.main --release -o bin/hearth-cli
blood build hearth.main --release -o bin/hearth
```

Server: `bin/hearthd --listen 127.0.0.1:PORT --media-port 0 --data-dir DIR --limits-connections 20000 --limits-connections-per-address 20000 --limits-logins-per-minute 100000`.

Accounts were created once per size, then reused from `accounts.json`:

```sh
bin/hearth-cli load ws://127.0.0.1:PORT/gateway --invite CODE --accounts accounts.json --users N --active 1 --rate 0 --seconds 1
```

Each benchmark run used a fresh copy of the post-signup data directory:

```sh
bin/hearth-cli load ws://127.0.0.1:PORT/gateway --invite unused --accounts accounts.json --users N --active 1 --rate 0 --seconds 5
bin/hearth-cli load ws://127.0.0.1:PORT/gateway --invite unused --accounts accounts.json --users N --active 100 --rate 20 --seconds 5
```

`RSS` is peak server `VmRSS` sampled every 100 ms; `CPU` is server process user+system seconds and
percent of wall; `DB` is the data directory after the run; `gen` is generator enqueue lateness.
The 10,000-user wall time (9.76 s idle, 9.95 s active) is dominated by connecting and resuming all
10,000 users. No run dropped, lost, repeated or reordered a delivery.

## Before the large-community change

The earlier build sent the full member list in every `Community` and the full community/users/read
snapshot in every `Session`, and stored a full `CommunityAdded` snapshot per member in the event
log. The active column below used 50 messages/s for 100/1000 users and 1 message/s at 10,000 (each
10,000 setup took ~285 s):

| Run | Users | Active | Rate/s | Secs | RSS MB | CPU s (%) | Delivery p50/p95/p99/max ms | Confirm p99 ms | DB MB | Load avg |
|---|---:|---:|---:|---:|---:|---:|---|---:|---:|---|
| 100 idle | 100 | 1 | 0 | 5 | 15.8 | 0.04 (0.8%) | 0 / 0 / 0 / 0 | 0 | 1.11 | 4.54 -> 4.25 |
| 100 active | 100 | 100 | 50 | 5 | 15.9 | 0.34 (6.7%) | 3.899 / 4.350 / 5.824 / 13.502 | 6.237 | 2.18 | 4.25 -> 3.91 |
| 1000 idle | 1000 | 1 | 0 | 5 | 253.6 | 2.81 (36.1%) | 0 / 0 / 0 / 0 | 0 | 50.33 | 3.91 -> 3.76 |
| 1000 active | 1000 | 100 | 50 | 5 | 253.5 | 4.02 (51.5%) | 6.342 / 8.673 / 16.506 / 37.646 | 20.192 | 51.34 | 5.54 -> 5.18 |
| 10000 idle | 10000 | 1 | 0 | 5 | 20370.4 | 287.90 (98.1%) | 0 / 0 / 0 / 0 | 0 | 2145.61 | 10.89 -> 11.49 |
| 10000 active | 10000 | 100 | 1 | 3 | 20341.9 | 283.72 (99.3%) | 297.462 / 1099.105 / 1106.525 / 1109.494 | 1109.511 | 2145.71 | 11.16 -> 11.61 |

Sign-up DB grew from 0.59 MB of `CommunityAdded` rows at 100 users to 2.1 GB at 10,000; Session
reply sizes were 21,268 B / 207,769 B / 2,068,770 B at 100 / 1,000 / 10,000 users.

## After the large-community change

`Community` now carries `member_count` and `me`; `Session.users` contains only the reader, people
in their directs/groups and people in visible voice channels. `CommunityAdded` is logged as a
reference and filled in on replay. 1,000 and 10,000 users are in one community, active runs use
100 senders at 20 messages/s total:

| Run | Users | Active | Rate/s | Secs | RSS MB | CPU s (%) | Delivery p50/p95/p99/max ms | Confirm p99 ms | Gen p99 ms | Dropped | Lost / repeated / OOO | DB MB | Load avg |
|---|---:|---:|---:|---:|---:|---:|---|---:|---:|---:|---|---:|---|
| 1000 idle | 1000 | 1 | 0 | 5 | 21.1 | 0.18 (3.5%) | 0 / 0 / 0 / 0 | 0 | 0 | 0 | 0 / 0 / 0 | 1.82 | 16.53 -> 15.85 |
| 1000 active | 1000 | 100 | 20 | 5 | 21.8 | 0.79 (15.3%) | 7.165 / 14.576 / 19.270 / 22.134 | 20.403 | 0.244 | 0 | 0 / 0 / 0 | 5.37 | 15.85 -> 14.82 |
| 10000 idle | 10000 | 1 | 0 | 5 | 106.1 | 4.29 (44.0%) | 0 / 0 / 0 / 0 | 0 | 0 | 0 | 0 / 0 / 0 | 10.11 | 9.83 -> 10.03 |
| 10000 active | 10000 | 100 | 20 | 5 | 109.1 | 9.32 (93.6%) | 534.518 / 822.555 / 851.973 / 872.295 | 865.636 | 2.323 | 0 | 0 / 0 / 0 | 11.19 | 11.23 -> 11.21 |

Measured Resume `Session` reply size: 1,314 B at 1,000 users and 1,312 B at 10,000 users (was
207,769 B and 2,068,770 B).

| Target | Result |
|---|---|
| 10,000 idle under 300 MB | **PASS** 106.1 MB (was 20,370 MB) |
| Sign-in snapshot under 64 KB at 10,000 | **PASS** 1,312 B (was 2,068,770 B) |
| Delivery p99 at most 100 ms | **PASS** at 1,000 (19.3 ms); **MISSED** at 10,000 (852.0 ms at 20 msg/s; was 1,106 ms at 1 msg/s) |
| p99 server time at most 10 ms | **MISSED / unmeasured p99.** No per-request timer exists. At 10,000 active, sender confirmation p99 was 865.6 ms and total server CPU per sent message was 93.2 ms (100 messages, 1,000,000 deliveries), both above 10 ms. At 1,000 active, confirmation p99 was 20.4 ms and average CPU per message was 7.9 ms, but p99 server time is not proven. |

## Profile evidence and the gate thread

`perf` exists; unprivileged access is blocked by `perf_event_paranoid=4`, so profiling used
`sudo perf record -F 199 -g -p PID` on a `--symbols` release build of the final server and
`perf report --stdio --children -g none`.

- 10,000 active run (2,330 samples; the load tool connects all users then sends, so this includes
  setup and sending): **65.7% in `gate.Gate` outbound** (`flush_slot` 59.4%,
  `handle_outbound` 60.6%, `sendto`/`__send` 58.5%, mostly kernel TCP send). The chat loop was
  34.3% (`Engine.resume` 27.5% during setup, `Engine.session` 17.7%, `Engine.dispatch` 27.6%),
  and bsqlite SQL was 4.5% at its largest frame.
- Yes, the single gate thread is the limit for active 10,000-user delivery: it owns all 10,000
  socket writes per message, and is the largest sampled cost. No gate threads were added in this
  change. Nothing in the profile points at member scans or community serialization as the active
  bottleneck.

## Remaining member/connection loops

- Removed from the hot path: full member list in `Community`; whole-community `Session`; full
  community copy in `CommunityAdded` log entries; `in_any_community` now checks the per-community
  membership map in O(1) per community instead of scanning members.
- Mentions of everyone write one broadcast row per timeline/sequence (`messages.broadcasts`, newest
  100), never one row per member; clients add broadcasts to read marks. The write-count test checks
  that a 1,000-member community writes no more than a small one.
- Found but not changed: `groups_with` scans the small per-server direct/group map on `OpenDirect`;
  fleet blocked-list application reads the blocked list on `Enter`/`Resume`; ban checks do one DB
  lookup per join; kick/leave/role changes clone and walk the community member list on those
  management requests. None appeared in the active profile; the remaining loops are management
  paths rather than per-message work.

## Sign-up

Argon2id runs on one password-worker thread. Sign-up rate is from the account file/creation time
(setup wall includes the 1 s idle hold and connection resume):

| Users | Sign-up time | Rate | DB after sign-up |
|---:|---:|---:|---:|
| 1000 | 55.58 s | 17.99 users/s | 1.8 MB (was 50 MB) |
| 10000 | 569.84 s | 17.55 users/s | 11 MB (was 2,146 MB) |

## Chat-thread cost on a 10,000-member community

In-engine benchmark on the release build: in-memory SQLite, all 10,000 members connected, only
`Engine.step` time measured (JSON decode, dispatch, storage and outbox encoding; gate sending is
excluded). Before is the merged build; after is the median of three runs on the shared host
(load average roughly 8-14). All numbers are milliseconds on the chat thread:

| Operation | Before | After |
|---|---:|---:|
| Create a channel | 0.65 | 2.94 (now also sends `ReadMoved` for the new channel) |
| Change a role everyone has | 1.54 | 1.60 |
| Set a channel permission (hidden channel becomes visible to 10,000) | **108.93** | **2.74** |
| Join | 1.38 | 1.11 |
| Leave | 1.28 | 1.71 |
| Kick | 1.25 | 1.72 |
| `Members` first page | 0.101 | 0.054 |
| `Members` search with no match | 0.549 | 0.004 |
| `GetUsers` with 100 IDs | 4.408 | 0.031 |
| Resume | 0.649 | 0.227 |

No operation is above the 20 ms target after the change. The previous 108.93 ms SetOverwrite case
came from per-member `Messages.latest` + `Reads.get` queries (20,000 for 10,000 newly visible
members) and one encoded frame per member; it now loads one latest value and one read-mark query
per channel and batches identical events into one encoded frame per content. Member search now
uses lowercased names stored in the name and display indices, binary-searches both prefix ranges
to reject a no-match search in O(log N), and bounds each search scan to 100,000 entries (returning
`RateLimited` if exceeded). `GetUsers` and membership checks use `members_by_user`; map/vector
`values()` loops on the hot paths were replaced with `values_view()` to avoid cloning whole
communities.

`MemberCount` updates suppressed by the 5 s throttle are remembered and flushed by `tick`; the
chat thread stays on its 1 s tick while a count is owed. The 200-member presence crossing no
longer emits a frame burst: the client clears stale presence from `member_count` and keeps only
directs and communities of at most 200; shrinking refreshes presence through the next `Members`
page, `GetUsers` answer or presence change.

## Several connection threads (commit `eb8a21e`)

Default settings on the shared 16-core machine (8 connection threads), 20 messages a second for 10 s, server and load tool on the same machine:

| Users | Deliveries | p50 | p99 | Max | Confirmation p99 | Peak memory |
|---:|---:|---:|---:|---:|---:|---:|
| 1,000 | 200,000 | 5.4 ms | 13.9 ms | 17.9 ms | 14.0 ms | 23 MB |
| 10,000, run 1 | 2,000,000 | 9.6 ms | 31.4 ms | 50.1 ms | 24.7 ms | 111 MB |
| 10,000, run 2 | 2,000,000 | 9.1 ms | 17.1 ms | 32.9 ms | 17.5 ms | 111 MB |

Nothing was lost, repeated or out of order. With one connection thread the 10,000-user p99 was 852 ms before the change.
