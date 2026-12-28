# Performance

Machine: 16-core arm64 Neoverse-V2, 30 GiB RAM, Ubuntu 24.04, kernel 7.0.0, loopback networking,
`ulimit -n 1048576`. Other agents shared the host; load average is recorded per run. Binaries were
release builds with `BLOOD_CC=/home/ubuntu/dev/hearth/tools/cc`:

```sh
blood build hearthd.main --release -o bin/hearthd
blood build hearth_cli.main --release -o bin/hearth-cli
blood build hearth.main --release -o bin/hearth
```

Server: `bin/hearthd --listen 127.0.0.1:PORT --media-port 0 --data-dir DIR --limits-connections 20000 --limits-connections-per-address 20000 --limits-logins-per-minute 100000`.
Accounts were created once per size, then reused from `accounts.json`:
`bin/hearth-cli load ws://127.0.0.1:PORT/gateway --invite CODE --accounts accounts.json --users N --active 1 --rate 0 --seconds 1`.
Each run used a fresh copy of the post-signup data directory:

```sh
bin/hearth-cli load ws://127.0.0.1:PORT/gateway --invite unused --accounts accounts.json --users N --active 1 --rate 0 --seconds 5
bin/hearth-cli load ws://127.0.0.1:PORT/gateway --invite unused --accounts accounts.json --users N --active 100 --rate 50 --seconds 5
```

`RSS` is peak server `VmRSS` sampled every 100 ms; `CPU` is server process user+system seconds and
percent of wall; `DB` is the data directory after the run; `gen` is generator enqueue lateness.
For 10,000 users the wall time (293 s idle, 285 s active) is dominated by resume/session setup.

| Run | Users | Active | Rate/s | Secs | RSS MB | CPU s (%) | Delivery p50/p95/p99/max ms | Confirm p99 ms | Gen p99 ms | Dropped | Lost / repeated / OOO | DB MB | Load avg |
|---|---:|---:|---:|---:|---:|---:|---|---:|---:|---:|---|---:|---|
| 100 idle | 100 | 1 | 0 | 5 | 15.8 | 0.04 (0.8%) | 0 / 0 / 0 / 0 | 0 | 0 | 0 | 0 / 0 / 0 | 1.11 | 4.54 -> 4.25 |
| 100 active | 100 | 100 | 50 | 5 | 15.9 | 0.34 (6.7%) | 3.899 / 4.350 / 5.824 / 13.502 | 6.237 | 0.059 | 0 | 0 / 0 / 0 | 2.18 | 4.25 -> 3.91 |
| 1000 idle | 1000 | 1 | 0 | 5 | 253.6 | 2.81 (36.1%) | 0 / 0 / 0 / 0 | 0 | 0 | 0 | 0 / 0 / 0 | 50.33 | 3.91 -> 3.76 |
| 1000 active (repeat) | 1000 | 100 | 50 | 5 | 253.5 | 4.02 (51.5%) | 6.342 / 8.673 / 16.506 / 37.646 | 20.192 | 0.065 | 0 | 0 / 0 / 0 | 51.34 | 5.54 -> 5.18 |
| 10000 idle | 10000 | 1 | 0 | 5 | 20370.4 | 287.90 (98.1%) | 0 / 0 / 0 / 0 | 0 | 0 | 0 | 0 / 0 / 0 | 2145.61 | 10.89 -> 11.49 |
| 10000 active | 10000 | 100 | 1 | 3 | 20341.9 | 283.72 (99.3%) | 297.462 / 1099.105 / 1106.525 / 1109.494 | 1109.511 | 0.736 | 0 | 0 / 0 / 0 | 2145.71 | 11.16 -> 11.61 |

Repeats: under load average 20-29, 100 active was 17.8 ms p99 and 1000 active 33.3 ms p99; the
lower-load repeats above were 5.8 ms and 16.5 ms. No run lost, repeated or reordered a delivery.

## Sign-up

Argon2id runs on one password-worker thread. Sign-up rate is from the account-name file / account
creation time (setup wall includes the 1 s idle hold and connection resume):

| Users | Sign-up time | Rate | DB after sign-up |
|---:|---:|---:|---:|
| 100 | 6.28 s | 15.9 users/s | 1.1 MB |
| 1000 | 65.39 s | 15.3 users/s | 50 MB |
| 10000 | 879.24 s | 11.4 users/s | 2146 MB |

## Targets and misses

- **10,000 idle users under 300 MB: MISSED by ~68x (20,370 MB).** One thousand idle already used
  254 MB. The Resume reply contains the whole community, users list and read marks: measured Session
  reply size is 21,268 B at 100 users, 207,769 B at 1000 and 2,068,770 B at 10,000. The server's
  allocator high-water grows by roughly one Session buffer per connection. Sign-up also publishes
  a `CommunityAdded` event containing the full growing community for every member (`pkg/chat/spaces.blood`
  `add_member`); the event log grew from 398 rows / 0.59 MB at 100 to 10,441 rows / 2.1 GB at 10,000.
- **p99 server time at most 10 ms: NOT PROVEN / LIKELY MISSED.** The server exposes no per-request
  timer. Sender confirmation p99 (includes generator and network) was 6.2 ms at 100 active and
  20.2 ms at 1000 active. Server CPU per sent message was 1.4 ms at 100 receivers and 16.1 ms at
  1000 receivers, already above 10 ms at 1000.
- **p99 delivery at most 100 ms:** PASS at 100 active (5.8 ms) and 1000 active (16.5 ms). **MISSED
  at 10,000 active:** even 1 message/s gave p50 297 ms, p99 1106 ms. The lowest positive integer rate
  already has p50 above 100 ms, so no rate met the target; lower fractional rates were not run
  because each 10,000 connection setup takes ~285 s.

## Profile evidence

`perf` exists; unprivileged access is blocked by `perf_event_paranoid=4`, so profiling used
`sudo perf record -F 199 -g -p PID` on a `--symbols` release build (same code) and
`perf report --stdio --children -g none`.

- 1000 idle resume profile (611 samples): 71.3% in `gate.Gate` outbound (`flush_slot` ->
  `sendto`/`__send`, 65.7% kernel send); 20.1% in `chat.Engine.session`, including 18.4% bsqlite
  queries (`store.Log.Sql` scalar and `marks_for`), 5.3% JSON Frame/Session encoding, and 1.05%
  `Engine.session_users`. The large frames are the cost.
- 1000 active profile: 67.5% `Gate` flush/send; 24.4% `Engine.dispatch`; 21.5% SQLite/SQL paging
  and execution; 5.1% `Engine.send`; 4.0% publish/send_frame; 4.0% `std.json.encode`.
