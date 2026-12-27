# 02 Slack architecture: channel servers, Flannel, message ordering, unread state

## Recommendation

Hearth should copy Slack's **semantic** core, not its operational machinery:
- **Ordering domain is the channel.** No global order across channels; every channel event (message, edit, delete, reaction, thread reply, membership change) gets a per-channel monotonic sequence assigned by a single authority (one channel actor in-process; in a fleet, the channel's owner node via consistent hash). Message ID = (channel_id, seq); never order by wall clock. Clients may briefly show optimistic near-simultaneous sends in a different order and converge to server order on refetch (Slack explicitly accepted this).
- **Three planes, only one durable.** API/storage is source of truth; realtime gateway is ephemeral and reconstructible; the edge/bootstrap layer is an optional cache. Persist before broadcast (Slack's 2020 posture); the realtime tier holds nothing irreplaceable. Typing/presence are transient and never persisted; presence is scoped to visible users.
- **Lazy bootstrap + view subscriptions from day one.** Do not send the whole space like Slack's pre-2017 `rtm.start`; send a tiny session snapshot, paginate channels/messages on demand, and subscribe gates only to channels/views that are open. This is the cheap 90% of Flannel's lesson without building Flannel.
- **Unread = one read cursor per (user, conversation)**, stored as last-read message ID/seq, not per-message read rows. Unread count, mention count, has_unread are **derived server-side** and pushed as authoritative values; clients reconcile via a counts endpoint on reconnect. Default cursor is monotonic (max-wins); explicit "mark as unread" may move it back. Own messages are always read. Threads get their own read cursors or follow state so a busy thread does not pin the whole channel unread.
- **Mark-read is debounced** (Slack recommends ~5s per channel), saved, then broadcast to all connections of that user so badges sync across devices. On shutdown flush pending marks.
- **Partition by channel ID everywhere** (messages table, owner node, gateway subscriptions). In a single binary this is an index `(channel_id, seq)`; in a fleet it lets one node own order + storage partition for a channel and lets cross-server shared channels route to the channel's home node with one copy.
- **Notification prefs split "what" from "how"** now: `what ∈ {all, mentions, mute}` and delivery toggles separately, evaluated server-side (Slack took years to untangle the old four-model mess).
- **Design multi-tenant/channel sharing around a global channel ID from v1**, but partition spaces by home node. Shared channels on Slack cost years because the workspace was the sharding/tenancy unit; Hearth should never need that migration.

What to **skip**:
- Skip Flannel (edge PoP cache, consistent-hash team affinity, predicted prefetch, edge fan-out), Consul/CHARMs, multi-region gateways, Envoy draining, Presence Servers, MySQL/Vitess. They solve millions of connections and thousands-of-workspaces hot spots; a self-hosted single binary or small fleet does not have them. Keep Flannel's principles: cache at the edge only if needed, fan out one copy per downstream hop, pub/sub instead of broadcast-everything.
- Skip channel servers holding history in memory as a source of truth, and skip their old on-disk queue (Slack removed it). Skip a global sequence/atomic broadcast guarantee.
- Skip duplicating channel data per recipient workspace (Slack rejected it for shared channels: one copy, home shard, routing).
- Skip per-user per-message fan-out copies at the source when a gateway/edge can multiplex; plan fanout as "one event per subscribed gateway, gateway expands to sessions".
- Skip client-side notification-count computation and fragile JSON preference blobs without read-time migration fallbacks.

## Evidence (primary Slack sources)

**Channel servers, gateways, fan-out** — [Real-time Messaging, Slack Engineering 2023](https://slack.engineering/real-time-messaging/)
- Channel Servers (CS) are stateful, in-memory, hold some channel history, mapped to channel IDs by consistent hashing; ~16M channels/host; ID is hashed to one host; CHARMs manage ring via Consul; replacement ready <20s; affected teams see elevated latency <20s.
- Gateway Servers (GS) are stateful, hold user info + WebSocket channel subscriptions, deployed in many regions; on connect, Webapp gives channels, GS subscribes asynchronously to the CSs owning them.
- Send path: client → Webapp API → Admin Server (stateless) → CS by hash → every subscribed GS worldwide → every client subscribed to channel ID. Events (persisted state changes) take the same path; transient events (typing) enter at GS and go CS → GSs. Delivery "across the world in 500ms".
- Presence Servers hash users; clients receive presence only for visible users, via GS proxy.

**Ordering** — [Software Engineering Daily #722 transcript, Keith Adams (Slack), 2018](https://softwareengineeringdaily.com/wp-content/uploads/2018/11/SED722-Slack-Architecture-2.0.pdf)
- Channel ≈ atomic broadcast (agreement, validity, integrity, total order); Slack deliberately relaxes it for humans.
- "The domain of ordering inside Slack is the channel. There is no global ordering of events that is not within a single channel"; same-microsecond messages across channels have no defined order.
- Channel servers form a consistent-hash ring by channel ID (~40 servers at the time); the owning CS is "the thing that actually gets to decide what goes out in what order" and provides the total order within a channel.
- Message uniquely identified in the world by channel ID + timestamp; the timestamp is fully ordered by channel servers; MySQL `messages` is store of record.
- Moving sends from WebSocket-to-message-bus to the REST `chat.postMessage` endpoint gave up strict last-few ordering: sender and observer can briefly see opposite order, converging to store order later. CS on-disk queue was removed; realtime tier meant to be ephemeral.

**Durability / storage sharding** — [Scaling Datastores at Slack with Vitess, 2020](https://slack.engineering/scaling-datastores-at-slack-with-vitess/)
- "Every message sent in Slack is persisted before it's sent across the real-time websocket stack and shown to other members of the channel."
- 2.3M QPS peak (2M reads, 300K writes), median 2 ms, p99 11 ms.
- Workspace sharding caused hot spots for large teams; moved to sharding message data by channel ID via Vitess.

**Shared channels / tenancy** — [How Slack Built Shared Channels, 2019](https://slack.engineering/how-slack-built-shared-channels/)
- Two backend systems: webapp (HTTP, DBs, jobs) and real-time message servers (fan-out over WebSockets). New message: API → webapp → persisted in DB and sent to message servers → clients in channel.
- Workspace assigned to a DB shard, messaging shard, search shard; workspace = tenancy/partition unit.
- Shared channel: one copy of all content on the originating workspace's shard; `shared_channels` bridge rows per workspace (channel ID, target/origin workspace, property overrides); reads/writes route to the home shard. Copying to both shards risked divergent histories and scale.
- Privacy decoupled from ID prefix/table into explicit `is_private`; `conversations.*` API unified channel-like objects.
- Flannel had to learn external users and subscribe to external presence + membership events; fallback to Web API risked overwhelming the backend; O(n) visibility operations had to be cached/eliminated. Largest customers: 160k active users, 5k shared channels.

**Unified Grid** — [Unified Grid, 2024](https://slack.engineering/unified-grid-how-we-re-architected-slack-for-our-largest-customers/)
- Org-level shard; cross-workspace channels stored there; backend queries workspace then org shard; permissions checked at both levels.
- After Vitess, messages sharded by channel ID; clients moved to org-level store; RTM changed to stop fanning org-wide data to every workspace; "relevant workspaces" capped at 50 per user.
- Lesson: workspace-centric model caused a multi-year every-API migration.

**Flannel** — [Flannel, 2017](https://slack.engineering/flannel-an-application-level-edge-cache-to-make-slack-scale/)
- Application-level edge cache; client connects to Flannel, which collects startup data, opens its own WebSocket to the main region, returns a slim snapshot, and prefetches likely-needed objects (e.g. mentioned user).
- Consistent hashing by team+region for cache affinity; serves 4M simultaneous connections and 600K queries/s at peak (2017).
- Bootstrap payload: 7x smaller at 1.5k users, 44x at 32k users.
- Planned/ongoing: single copy per Flannel server for fan-out, clients move from "all team events" to pub/sub on current view (presence events cut 5x).
- Problem it solved: startup time, client memory, reconnect cost, reconnect storms at tens of thousands of users.

**Unread and read cursors** — [conversations.mark docs](https://docs.slack.dev/reference/methods/conversations.mark), [conversations.info docs](https://docs.slack.dev/reference/methods/conversations.info), [conversations.history docs](https://docs.slack.dev/reference/methods/conversations.history)
- `conversations.mark(channel, ts)` "sets the read cursor"; stored in DB and "broadcast via the message server to all open connections for the calling user." Docs advise a client timer, ~5s, one call per channel while following a busy channel or scrolling back; flush on shutdown/logout.
- `conversations.info` returns `last_read`, `latest`, `unread_count`, `unread_count_display` (docs: some fields such as unread counts are included for DMs in the API response). Unread is therefore derived from a cursor, not stored per message.
- `conversations.history` supports `oldest`/`latest` by sortable `ts`, `inclusive`, cursor pagination; returns newest first; max limit 999 (recommended <=200); message `ts` uniquely identifies a message within a conversation; messages and channel events share sortable `ts`.

**Server-side unread/notification state** — [Reducing Slack's memory footprint, 2017](https://slack.engineering/reducing-slacks-memory-footprint/), [How Slack Rebuilt Notifications, 2026](https://slack.engineering/how-slack-rebuilt-notifications/), [Tracing Notifications, 2023](https://slack.engineering/tracing-notifications/)
- Tiny background client polls an endpoint returning `has_unreads` + `mention_count` from memcache; server computes notification counts, unread state, and a `desktop_notification` WebSocket type because client-side logic was moved server-side for a thin client.
- Notification rebuild: four conflicting preference models (desktop/mobile, what/how coupled, stale sync) → one hierarchy: what (all posts / mentions+DMs / mute) × push toggles × advanced; server stores explicit `desktop_push_enabled`; read-time fallback mapping used for migration with rollback safety; a malformed field plus memcache flush once reset preferences.
- Notification flow traced per notification (`notification_id` as trace ID, span links to sender trace); `@here`/`@channel` can fan to hundreds of thousands of users, billions of spans — keep delivery/observability per-recipient well-separated from the send path.

**Events API delivery semantics** — [The Events API docs](https://docs.slack.dev/apis/events-api/)
- HTTP delivery: respond 2xx in 3s or Slack retries up to 3 times (immediately, 1 min, 5 min; hourly for 24h with Delayed Events); `event_id` is globally unique per event; `event_ts`/`ts` are sortable; docs describe it as best-effort and do not promise delivery order. Treat events as idempotent, dedupe on ID, apply only if newer than state.

**Secondary, not primary-verified** (treat as UNVERIFIED): third-party tests report `unread_count` includes the user's own messages while `unread_count_display` excludes them/join noise; Slack `conversations.mark` moves `last_read` in either direction (mark-as-unread); threads carry separate `last_read`/unread state via `thread_marked`/`subscriptions.thread.getView`; `client.counts` returns per-conversation counts/badges.

## Risks and open questions

- **Owner failover and fencing (fleet):** a single channel owner gives order, but a split-brain or unpersisted in-memory event can reorder or lose messages. Persist before broadcast and allocate sequence in durable storage or under a lease/epoch with fencing; otherwise Hearth repeats Slack's "ephemeral message disappears on refetch" failure.
- **Read cursor semantics:** `last_read` alone cannot express per-thread unread, edited/deleted messages, or backfilled history; decide now whether threads have separate cursors and whether mark-as-unread may move the cursor backward. Also cap/derive counts cheaply in busy channels (range count vs cached count).
- **Race between mark-read and new messages:** server-authoritative counts pushed to sessions must include messages arriving after the cursor; test reconnect reconciliation and ignore stale cursor updates by comparing sequences.
- **Lazy load + view subscriptions** add resume/cursor and gap-detection complexity (see topics 11, 28); subscribe per open view thrashes on fast switching; batch/debounce and always keep unread counts server-side.
- **No-cross-channel order** conflicts with a future unified Activity/Unreads feed across channels or fleet nodes; keep event timestamps (or per-user activity feed sequence) at write time so an inbox can be ordered later without a global write bottleneck.
- **Preference migration**: keep explicit columns/flags and read-time fallbacks; avoid in-place semantic flips on stored values (Slack's notification rebuild shows the rollback/cache pain).
- **Scale targets differ:** Slack's numbers (16M channels/CS, 4M Flannel connections, 2.3M QPS) are context, not targets; validate Hearth's actual fan-out cost and SQLite/Postgres limits in topics 08 and 30.
