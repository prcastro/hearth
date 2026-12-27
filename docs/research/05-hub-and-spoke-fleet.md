# 05 — Hub-and-spoke fleet topology

## Recommendation

Ship **one binary with three roles**: `solo` (default), `hub`, and `node`. `solo` is a
node with an in-process loopback hub, so a single server has no extra config or ports.
A fleet is a star: nodes always dial **out** to the hub; the hub never dials nodes.

**Split data vs. control**
- **Hub (control plane):** node registry, global user lookup (`user@node` → node),
  presence hints, routing/interest table, shared-channel directory, short-TTL
  store-and-forward queue. It stores **no message history, blobs, search index or
  voice media**.
- **Node (data plane):** owns its users, channels, message log, blobs, search, and
  voice SFU. Local traffic never leaves the node. Per-channel order is owned by the
  channel's owning node.
- **Routing:** node→hub→node over one authenticated, persistent TLS connection per
  node (WebSocket over TLS is sufficient in v1). Nodes register interest in remote
  channel/user IDs; the hub forwards only to nodes with interest (NATS-leaf shape).
  Envelopes carry the originating node's signature; the hub relays them unchanged.
- **Identity:** node identity = hostname + Ed25519 keypair; user identity =
  `alice@node.example` (node is authoritative for its users). Hub has its own keypair;
  nodes pin it at enrollment. Enrollment is an admin-issued one-time token or manual
  approval; first contact is TOFU only in dev mode. Global uniqueness is proven by
  DNS control or admin approval (tie to topic 20).
- **Trust:** closed by default — a node trusts the hub it enrolled with and only the
  peers/orgs explicitly allowed. Node events are signed by the origin node, so a
  compromised hub can drop or delay but cannot forge user messages. TLS 1.3 for
  transport; optional node mTLS for enterprise. No open federation.

**Per deployment mode**
- **Single:** run `solo`; hub code is dormant, no fleet listener, local accounts only.
- **Community fleet:** one small hub (community-run or a designated member's VPS or
  even a node in `hub+node` mode), many member nodes. Users register on a node;
  cross-node DMs and shared channels route through the hub. Public community nodes
  may allow open registration on the node, but joining the fleet still requires hub
  approval. Offline nodes get a bounded queue at the hub; local channels keep working
  during a hub outage, cross-node traffic degrades to queued/failed.
- **Enterprise fleet:** hub adds OIDC/LDAP/SCIM login and policy, sits in a DMZ,
  nodes dial out from regional networks. Put `org_id`/tenant in every envelope;
  inter-org and inter-region sharing is allowlisted per channel. Nodes hold content
  for data residency; hub sees only routing metadata. If legal/political trust differs,
  run a separate hub per trust domain rather than multi-tenancy on one hub.
- **Voice/media later:** hub carries signaling and optional relay fallback for NAT
  cases, never media by default; media stays node-local or node-to-node direct.

## Evidence

| System | Shape | What to copy | What to skip |
|---|---|---|---|
| NATS leaf nodes | Leaf dials hub outbound; interest-based forwarding; hub sees one link per leaf; accounts isolate subjects; creds bind leaf to an account; TLS `verify` | Outbound-only spokes, one link per node, interest routing, per-node credentials, account boundary | One global default-account subject space; hub as message/JetStream store (leaves need separate JetStream domains to avoid collisions) |
| Nextcloud Global Scale | Independent nodes (own DB/storage/cache); Global Site Selector redirects login; Lookup Server maps user → node + policy; Balancer moves users | Lookup-server identity mapping, node-owned data, no central DB, data locality at huge scale | Heavy multi-component ops: three extra services + enterprise licensing |
| Mattermost connected workspaces | Bilateral admin-approved connection via encrypted invite + separate password (PBKDF2 since v11.0); channels then shared; DMs/member sync behind feature flags | Explicit mutual trust for partner orgs, admin consent, encrypted invite flow | Experimental status, O(n²) connections, no global directory/routing; plugins off by default in shared channels (v10.10) |
| XMPP S2S + components | Pairwise server federation via DNS SRV + TLS/Dialback; XEP-0238 defines permissive→verified→encrypted→trusted levels; XEP-0114 components are trusted and may write any `from@component-host` | `user@domain` identity, domain-based routing, tiered trust vocabulary | Full-mesh pairwise S2S, DNS-based trust, dialback, trusted components that can impersonate users; Prosody needs public port 5269 for S2S |
| Matrix federation | Homeserver owns users/rooms; `@user:server`; Ed25519 signing keys, well-known/SRV discovery, signed PDUs relayed via others; per-room `m.room.server_acl` allow/deny | Home-server data ownership, signed events with origin key, key rotation, per-room server ACLs | Open global federation, room DAG state resolution and abuse load (see topic 03); ACLs are network-layer only and non-compliant servers can ignore them |

Key sources:
- NATS leaf nodes https://docs.nats.io/learn/topologies/leaf-nodes (outbound dial, interest bridging, accounts/credentials, local clients hidden, JetStream domain collision); security https://docs.nats.io/learn/security (accounts, NKeys/JWT, mTLS).
- Nextcloud Global Scale https://nextcloud.com/blog/nextcloud-global-scale-how-it-works/ (independent nodes, no central DB/cache, GSS/Lookup/Balancer; Claro Drive 20M+ users, SUNET ~750k).
- Mattermost connected workspaces https://docs.mattermost.com/administration-guide/onboard/connected-workspaces.html (encrypted invite + password, PBKDF2 in v11.0, DMs/member-sync flags); shared channels https://docs.mattermost.com/onboard/shared-channels.html (experimental; plugins off by default from v10.10).
- XMPP federation levels https://xmpp.org/extensions/xep-0238.html (dialback not authentication; SASL EXTERNAL with CA certs); components https://xmpp.org/extensions/xep-0114.html (trusted to write `from` for any user at its hostname); Prosody S2S https://prosody.im/doc/s2s (port 5269, `s2s_secure_auth`, dialback exceptions).
- Matrix ACLs https://spec.matrix.org/v1.19/client-server-api/#server-access-control-lists-acls-for-rooms (allow/deny globs, IP literals, default deny, network-layer only, non-compliant servers); Server-Server API https://spec.matrix.org/v1.19/server-server-api/ (well-known/SRV, Ed25519 keys, signed events).

## Design consequences for Hearth

1. **Ports:** define a `FleetTransport` port (hub link, routing envelopes) separate from
   `Storage`; hub mode reuses the same binary with a hub-only storage adapter and no
   message/blob store.
2. **Envelope:** signed `{origin_node, origin_key_id, dest, kind, channel_id, seq,
   payload_hash, payload, sig}`; hub routes on metadata only. Keep payload opaque so
   node-to-node E2EE (topic 22) can be added without changing the hub.
3. **Offline delivery:** per-destination bounded queue at hub (count/bytes/TTL), sender
   gets `queued` vs `delivered`; never silently claim delivery. Nodes can fall back to
   local-only and reconnect with cursor resume (topic 11).
4. **Discovery/onboarding:** hub serves `/.well-known/hearth` (hub URL + public key);
   node enrollment is an admin-created join token bound to DNS name, with explicit
   approve/revoke in hub admin. Revocation must push to all nodes promptly.
5. **Key rotation:** node keys rotate with overlap; hub publishes directory versions;
   nodes cache directory and reject stale-key envelopes after a grace window. Reserve
   fields in v1 even if rotation UI ships later.
6. **Hub HA:** out of scope for v1; run hub on a small VPS with SQLite + backups. If hub
   dies, local nodes still serve local users. Postgres/HA hub is a later adapter.

## Risks

- **Hub is a SPOF and metadata chokepoint.** Hub outage blocks all cross-node traffic
  and presence; hub sees who talks to whom. Mitigate with local-first operation, minimal
  metadata, no hub message history, and later E2EE.
- **Hub compromise/censorship.** Signed origin envelopes prevent forgery but not
  dropping, delay, or traffic analysis. Node mTLS + pinning reduces MITM; E2EE needed
  before claiming confidentiality from hub operators.
- **Enrollment/namespace abuse.** Open enrollment invites spam and impersonation;
  require DNS proof or admin approval, rate-limit joins, and make revocation fast.
  Whether simple TXT proof is enough for community fleets is **UNVERIFIED**.
- **Partition and ordering.** Cross-node shared channels need a single owning node for
  sequence authority; hub queues must not reorder or duplicate after retries. Needs
  idempotency keys (topic 11) and tests.
- **Protocol/version skew.** Mixed-version fleets need capability/version handshake and
  a minimum supported version; otherwise old nodes corrupt routing expectations.
- **NAT/media cost.** Outbound-only nodes work for text, but voice/video between nodes
  behind NAT may need TURN/relay; hub bandwidth then grows. Keep media out of hub by
  default and measure relay cost later.
- **Enterprise data residency.** If hub queues plaintext messages, residency claims are
  weakened; document queue TTL and avoid persistent hub storage. Exact legal posture
  per jurisdiction is **UNVERIFIED**.
- **Overlay alternative.** Running nodes on a private mesh (Tailscale/WireGuard) could
  simplify trust for small fleets; not researched here (**UNVERIFIED**, see topic 26).
