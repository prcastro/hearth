# 30 Capacity and benchmarks: connections, memory, fan-out, latency

## Recommendation

Design for idle-connection density and linear per-channel fan-out, then benchmark those two first. One server process should hold all WebSocket sessions and channel subscriptions in memory, with one serialized event write per message and one shared pre-serialized payload copied to each subscribed session. Do not use a thread per connection and do not fan out by guild: subscribe sessions to channels and keep presence separate and sampled.

Proposed gates for our server (UNVERIFIED until measured on Blood):

| Metric | v1 gate (2 vCPU / 2 GB) | Scale target (8 vCPU / 16 GB) | Measurement |
|---|---|---|---|
| Idle WS connections | 10k at < 300 MB RSS | 100k at < 2 GB RSS | marginal RSS at 1k/10k/100k, TLS on |
| Memory per idle conn | <= 8 KB app + <= 16 KB kernel | same | RSS delta / `/proc/net/sockstat` |
| Connect + READY | server auth < 10 ms, p99 <= 100 ms | same | load-generator timestamps |
| Server message path | p50 <= 2 ms, p99 <= 10 ms (validate, commit, enqueue) | same | server-side spans |
| End-to-end delivery | p99 <= 100 ms same region, <= 500 ms global | same | sender send -> recipient recv |
| Fan-out cost | <= 2 us/recipient CPU; 1k recipients enqueue p99 <= 5 ms | 1M deliveries/s | microbench 1/10/100/1k/10k subscribers |
| Sustained throughput | 1k msgs/s; 10k deliveries/s | 10k msgs/s; 1M deliveries/s | mixed channels, 100M-post DB |
| Reconnect storm | 10x base login rate for 60 s, no failed READY, no leak | same | burst login + resume test |
| Slow consumer | queue capped at 256 KB / 1k events, disconnect, others unaffected | same | blocked-reader test |
| Heartbeat overhead | 30-60 s interval + jitter, < 5% idle CPU at conn target | same | N/interval pings |

The message path target matches Discord's measured 1.69 ms API dispatch + 357 us guild fan-out; the 500 ms global p99 is Slack's published figure. Set a per-event payload budget near Discord's ~166 B compressed MESSAGE_CREATE; at 166 B, a 1,000-member channel costs 166 KB per message and a 10k-member channel 1.66 MB per message, so fan-out bandwidth caps throughput before CPU does.

## What to measure (and how)

- **Per-connection memory and CPU:** measure RSS at 0, 1k, 10k, 100k idle connections after 1 h soak, with TLS off and on, and with/without per-message compression. Also measure kernel socket memory: `tcp_rmem`/`tcp_wmem` minimums of 4 KB (Phoenix used 1 KB/4 KB/16 KB) and `ulimit -n` (default 1024 limits you to ~1k connections). Report both app RSS and kernel buffers.
- **Fan-out:** one sender to N subscribers for N = 1, 10, 100, 1k, 10k; and M channels x small subscriber sets. Record server CPU microseconds per delivery, enqueue-to-write p50/p99/p999, bytes delivered, and whether cost is linear. Test 1k channels of 10 subscribers to catch per-channel actor/index overhead.
- **Latency breakdown:** timestamp each stage (WS frame read, parse/authz, DB commit, event log append, fanout, socket write, client receive). Separate local loopback from same-region WAN. Report p50/p99/p999 only at >= 5 req/s; below that p99 is noise.
- **Throughput and saturation:** msgs/s single hot channel vs many channels; deliveries/s; write commits/s with `synchronous=FULL` and `NORMAL`; 100M-message history so DB plans match production. Find the knee where p99 doubles, not the absolute max.
- **Churn and failure:** connect rate (logins/s), session resume rate, reconnect storm, heartbeat thundering herd, one slow/dead client, abrupt TCP resets. Discord's 2026 outage was a reconnect flood, not steady traffic: stress start-session limits and verify backoff/jitter.
- **Presence and member lists:** separate from messages; cap recipients to visible users/channel members. Zulip reports presence is its single biggest steady-state load and structurally quadratic.
- **Method:** load generator on a separate host or pinned cores, fixed CPU quota, exact hardware/kernel/FS/compiler flags, server-side and client-side clocks, 24 h soak for leak detection, and a shared baseline script so every change is compared on the same workload. Report the raw config and hardware, as Mattermost does.

## Evidence

| System | Concrete number | Source |
|---|---|---|
| ejabberd (XMPP) | 2M concurrent users on one 40 vCPU / 160 GiB node, ~28 KB per online user, 550 logins/s, connect+auth < 10 ms, 33k idle pings/s, TLS disabled for the test | https://www.process-one.net/blog/ejabberd-massive-scalability-1node-2-million-concurrent-users/ |
| WhatsApp | 2,277,845 TCP sockets on 24 logical cores / ~100 GB FreeBSD box, 41.9% idle CPU, 27 GB free; peak 2.8M conns, 571k pkts/s, > 200k distributed msgs/s; ~50 KB/socket including kernel | https://blog.whatsapp.com/1-million-is-so-2011 |
| Phoenix/Elixir | 2M idle WebSockets on 40 cores / 128 GB; ~58 GB used (~29 KB/conn, secondary report); 1.3M single-pubsub hit 5 s broadcasts; sharded pubsub restored 1 s broadcast to 2M; 450k conns on 4 cores / 15 GB | https://phoenixframework.org/blog/the-road-to-2-million-websocket-connections |
| Discord | 5M concurrent users (2017); single guild process fans out to session processes; `send/2` 30-70 us caused 900 ms-2.1 s fan-out; 15k sessions per relay, 500k sessions per session node; Midjourney guild 10M members / 1M online | https://discord.com/blog/how-discord-scaled-elixir-to-5-000-000-concurrent-users ; https://discord.com/blog/maxjourney-pushing-discords-limits-with-a-million-plus-online-users-in-a-single-server |
| Discord path (2026) | sample trace: 1.69 ms API dispatch, 357 us guild fan-out; a degraded guild took ~16 min for sessions to reconnect; reconnect flood OOM'd gateway nodes | https://discord.com/blog/tracing-discords-elixir-systems-without-melting-everything ; https://discord.com/blog/behind-the-scenes-of-the-3-25-26-voice-outage |
| Discord payload | streaming zstd cut MESSAGE_CREATE from ~270 B to ~166 B; compression ~45 us vs ~100 us zlib per payload | https://discord.com/blog/how-discord-reduced-websocket-traffic-by-40-percent |
| Slack | Channel Servers hold ~16M channels per host, tens of millions of connected clients; Gateway Servers are stateful, regional, hold WS subscriptions; CS sends to subscribed GSs only, then GS to clients; worldwide delivery in 500 ms | https://slack.engineering/real-time-messaging/ |
| Matrix Synapse | 40 events/s ~ 50k simultaneous users; each community Python worker maxes 1 core and spends 25% CPU on cache/event listening; 3x spike saturates workers; Pro Rust worker < 3% CPU, one per host, ~5x less memory | https://element.io/blog/scaling-to-millions-of-users-requires-synapse-pro/ |
| Zulip | 1 Tornado process handles ~1000-1500 concurrent active users; 2k+ DAU needs 32 GB app + 32 GB DB; GET /events = 44% of requests at 1-3 ms; presence = 36% at 25 ms and quadratic; POST /messages avg 40 ms | https://zulip.readthedocs.io/en/stable/subsystems/performance.html ; https://zulip.readthedocs.io/en/stable/production/requirements.html |
| Mattermost | 8k concurrent users on 1 app node (`c6i.xlarge`, 4 vCPU/8 GB); 88k on 6 app nodes (16 vCPU/32 GB) + 5 DB nodes; 100k on 6 app + 6 DB (16 vCPU/128 GB) + 4 Elasticsearch nodes; test DB has 100M posts | https://github.com/mattermost/performance-reports/blob/main/ceiling-tests/v1/README.md ; https://mattermost.com/blog/scaling-mattermost-for-100000-users/ |
| Rocket.Chat | <= 500 concurrent: single instance 2 vCPU / 4 GiB; 500+: 4 vCPU / 8-12 GiB per instance; > 5,000: microservices, 16 vCPU / 12 GiB, 1 ddp-streamer pod per 500 concurrent; Node.js single-thread CPU is the first bottleneck | https://docs.rocket.chat/docs/reference-architectures |
| Mumble (voice) | 50 concurrent users on 512 MB; 10-40 kbit/s in and out per user; server forwards/copies voice packets without transcoding; CPU mostly TLS; no published 10k-user benchmark found | https://www.ionos.com/digitalguide/server/know-how/mumble-server-setup/ ; https://serverfault.com/questions/11635/how-many-resources-does-a-mumble-server-need |

Implications of the evidence:

- **Fan-out is quadratic in a guild/channel if done naively.** Discord's own math: 1,000 online users each sending once = 1M notifications. Slack and Discord both avoid per-connection work at the channel server by routing to subscribed gateway/session groups first. In one binary, index subscribers per channel and write the serialized event once; cost per delivery should be one bounded queue append, not permission recomputation or JSON encoding.
- **Idle density is cheap per connection but bounded by kernel and memory limits.** ejabberd/WhatsApp/Phoenix all sit in the 28-50 KB per connection range on full stacks; our own buffers can be far smaller because we control the protocol. Budget for kernel socket buffers separately; Linux defaults and `ulimit -n` will stop a benchmark at 1k before the app does.
- **Modern SaaS stacks are not the bar for a small self-hosted binary.** Mattermost needs 6x 16 vCPU/32 GB plus 6 DB nodes for 100k concurrent, and Rocket.Chat needs a pod per 500 users. We should beat them by an order of magnitude in memory per connection and still not promise 100k on 2 GB without measurement.
- **Message latency is dominated by the durable write and the recipient path**, not fan-out enqueue: Zulip spends 40 ms average on POST /messages, Discord 1.69 ms dispatch + 357 us fan-out, Slack 500 ms globally. Keep the DB commit and fsync off the fan-out critical section only if ordering permits; measure the trade-off with topic 34's SQLite numbers.
- **Presence is a separate capacity problem.** Zulip's presence endpoint is 36% of requests at 25 ms; Slack sends presence only for the visible subset. Never recompute full member lists on connect/fan-out (Discord's relay member-list copy stalled guilds tens of seconds).

## Risks

- Every number above comes from different hardware, workloads and years; most are idle-connection records, not busy chat. Cross-vendor comparison is only directional.
- Our target table is a proposed gate, not measured; Blood's runtime, HTTP/WebSocket stack, allocation behavior and TLS cost are unverified until the topic 33/34/47 spikes run.
- Fan-out bandwidth can dominate: 10k subscribers x 166 B x 10 msg/s = 16.6 MB/s. Plan compression and a payload budget; otherwise "fast" fan-out saturates NICs first.
- Per-connection memory estimates exclude kernel TCP buffers and TLS state; a 100k-connection test can pass app RSS and still fail in the kernel or hit FD/port limits.
- Presence, typing, read receipts and reconnect storms are the load spikes that break servers (Discord's outage, Slack's hourly spikes); benchmark them separately from steady message traffic.
- A single benchmark machine shared by 50 agents is noisy; pin CPUs or use a separate load generator, and never publish a p99 from a sub-5 req/s run.
