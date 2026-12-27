# 04 Self-hosted chat servers compared

## Recommendation

None of the five fits Hearth's "one tiny binary, minimal config, no extra infrastructure" goal, but Mattermost is the closest shape to copy: a single compiled server process plus one database, with bundled HTTP/API/notification logic and file storage as a pluggable directory or S3.

For Hearth:
- Ship **one process** that embeds its database (SQLite) by default, speaks HTTP/WebSocket directly, and serves static/uploaded files from a local directory. No broker, cache, search cluster or reverse proxy required.
- Treat S3 and an external Postgres as **optional ports**, not deployment prerequisites.
- Expose one data directory and one config file; TLS should be built in (ACME) or terminable by a reverse proxy.
- Reserve the anti-patterns seen in every competitor: memory leaks requiring container memory caps, mandatory cloud/paid tiers for HA and multi-instance, mandatory MongoDB replica sets, installer scripts that take over a dedicated host, and official clients that refuse self-hosted servers (Stoat).
- For a fleet (central server + nodes), learn from the paywalls: do not require a vendor, Kubernetes, NATS or a broker to run more than one instance.

## Evidence

### Mattermost
- Architecture: single compiled Go binary bundling REST API, auth, notification and data services; config in `config/config.json`; PostgreSQL 14+ only supported DB (MySQL deprecated in v11). Files can be local disk, NFS or S3. HA is enterprise-tier, multi-instance with load balancer and shared Postgres. Source: https://docs.mattermost.com/getting-started/architecture-overview.html and https://raw.githubusercontent.com/mattermost/docs/master/source/deployment-guide/software-hardware-requirements.rst
- Official sizing: 2 GB RAM for 1–1,000 users; 4 GB for 1,000–2,000, single server. Search limitations: PostgreSQL FTS misses email addresses, dashed terms/usernames, 1 MB document cap; Elasticsearch is needed at scale (enterprise). Same RST.
- Pain: recurring forum reports of memory growth/OOM on small hosts (e.g. https://forum.mattermost.com/t/possible-memory-leak/15278); vendor support recommends capping container memory because leaks are not prevented (https://support.mattermost.com/hc/en-us/articles/53176823763988); a v11.7+ Elasticsearch startup failure leak causes repeated OOM kills (https://support.mattermost.com/hc/en-us/articles/52122466890388). Older reports, versions differ; scale of impact UNVERIFIED.

### Rocket.Chat
- Stack: Node.js + MongoDB. Official requirements: MongoDB 8.0+; "Starter" (≤500 concurrent) baseline 2 vCPU/4 GiB for Rocket.Chat plus 3 MongoDB replica members at 2 vCPU/4 GiB each; multi-instance HA and Kubernetes microservices (NATS) are **premium-plan only**. Node.js is single-threaded, so one process saturates a core while host CPU is low. Source: https://docs.rocket.chat/docs/system-requirements and https://docs.rocket.chat/docs/reference-architectures
- File uploads: GridFS "not recommended"; requires S3/GCS/MinIO. Same page.
- Pain: forum threads on OOM-killed MongoDB with GridFS, leaks on upgrades (4.3.2→4.8.2), and 100% CPU/unresponsive after startup on 6.10/6.11; mostly older versions. Sources: https://forums.rocket.chat/t/mongodb-killed-by-oom-killer-because-of-gridfs-used-in-production-keeping-rocket-chat-6-13-1-with-mongodb-4-4-25-alive/21488, https://forums.rocket.chat/t/massive-memory-leak-when-upgrading-from-4-3-2-to-4-8-2/14639, https://forums.rocket.chat/t/rocket-chat-becomes-unresponsive-shortly-after-startup-high-cpu-usage-and-no-error-logs/20489
- Upgrades require stepping through every major version and matching MongoDB version. Source: https://docs.rocket.chat/docs/guidelines-for-updating-rocketchat

### Zulip
- Stack: many processes under supervisord: Django/uWSGI, Tornado push, nginx, PostgreSQL, RabbitMQ, Redis, memcached, queue workers, optional Smokescreen proxy; installer installs apt packages and expects Zulip to be the **only thing** on the machine (Ubuntu/Debian x86-64/aarch64 only). Sources: https://zulip.readthedocs.io/en/latest/overview/architecture-overview.html and https://raw.githubusercontent.com/zulip/zulip/main/docs/production/requirements.md
- Official sizing: 2 GB RAM + 2 GB swap for small installs, 4 GB/2 CPU at 100+ users; scalability guidance rises to 16 GB app + 16 GB DB at 400+ daily actives, 32 GB + 32 GB at 2,000+. Dedicated DB strongly recommended at scale; S3 recommended for uploads. Same requirements doc.
- Pain: minimal tiny-VPS installs need worker-count tuning and swap; non-Ubuntu hosting requires experimental Docker. Source: https://zulip.readthedocs.io/en/latest/production/requirements.html (dedicated-host rule above). User-facing complaints UNVERIFIED.

### Stoat (formerly Revolt)
- Official self-host: Docker Compose with web, API, WebSocket, file server, metadata/image proxy, push daemon, MongoDB, Redis-compatible KeyDB, RabbitMQ, MinIO (migrating to "silo"), Caddy, LiveKit for voice; 15 containers per third-party summary. Minimum 2 vCPU / 2 GB, 4 GB recommended for voice. Opens ports 80/443, 7881/tcp, 50000–50100/udp. Source: https://raw.githubusercontent.com/stoatchat/self-hosted/main/README.md
- Pain: "most official clients do not support self-hosted instances" (web/PWA only); breaking upgrades with manual migrations and secret moves (e.g. Feb 28 2026 `secrets.env` change warns losing secrets loses all files; Oct 2025 compose project rename; Sep 2024 Autumn rewrite migration); documented bug kicks users for oversized video. Same README.
- Status: Revolt rebranded to Stoat in Oct 2025; backend written in Rust. Source README and https://deepwiki.com/stoatchat/self-hosted (third-party, components UNVERIFIED against source).

### Spacebar (formerly Fosscord)
- Discord-API-compatible server in TypeScript/Node.js, originally Fosscord, AGPL-3.0. Sources: https://github.com/spacebarchat and https://alternativeto.net/software/fosscord/about
- Status: latest visible repo/commit activity around Aug 2024; Docker image stale; feature gaps reported (voice/video inconsistent). Sources: https://hub.docker.com/r/spacebarchat/server and forum reports. Current maintenance status UNVERIFIED; treat as not production-ready.
- Pain: self-hosting called operator-grade, not one-click; cannot federate with Discord.com; community rates Stoat as more mature. Source: https://forum.cloudron.io/topic/6592/fosscord-oss-discord/8

## Risks

- Comparison is skewed toward official docs and old forum threads; current-version memory/CPU behavior is UNVERIFIED and anecdotal.
- Mattermost/Zulip/Rocket.Chat are order-of-magnitude larger products; their feature set (SSO, compliance, search, integrations) is a reminder that "simple v1" will still face pressure to add enterprise features.
- Stoat and Spacebar are young; their stacks are moving targets and permissive-looking self-host setups still carry operational and client-support traps.
- Copying Mattermost's single-binary-plus-one-DB shape does not solve graceful HA; Hearth's fleet design must avoid Rocket.Chat's premium-only multi-instance gate.
