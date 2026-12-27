# 06 Permission models

## Recommendation

**v1: Discord-shaped roles and channel overwrites, evaluated by one pure in-process module behind an `Authz` port. No external policy engine, no DSL, no separate service.** Store the data so it can become a ReBAC tuple graph later without changing call sites.

### Model
- Principals are `user` or `bot` members of a server (same table, `kind` column); bots get the same checks plus an optional scope mask. `@everyone` is an implicit role held by every member, including bots.
- Actions are a closed enum in Blood with one stable bit position each (`VIEW_CHANNEL`, `SEND_MESSAGE`, `MANAGE_MESSAGES`, `CONNECT`, `SPEAK`, `MANAGE_CHANNEL`, `MANAGE_ROLES`, `MANAGE_MEMBER`, `KICK`, `BAN`, `STREAM`, ...). Never reuse a bit; unknown bits are preserved on read/write.
- Roles belong to a server: `id`, `name`, `color`, `position`, `permissions` bitmask. Role `position` is a hierarchy for management actions only, never for channel visibility.
- Channel overwrites are `(channel_id, target_kind=role|user, target_id, allow_mask, deny_mask)`. Three states per bit: allow, deny, inherit.
- Membership: `member(server_id, user_id, kind)` and `member_roles(server_id, user_id, role_id)`. Server owner is `server.owner_id`; `ADMIN` is a bit, not the owner.

### Evaluation (`check(member, action, channel) -> bool`)
1. Banned or timed-out: timeout strips every write action (read-only); ban strips everything.
2. Owner or `ADMIN` bit: allow all actions on every channel (short-circuit). Owner-only actions (transfer/delete server, assign owner) are separate and never implied by `ADMIN`.
3. Base mask = `permissions(@everyone) | union(permissions(role))`.
4. Apply `@everyone` channel overwrite: `p = deny ? 0 : allow ? 1 : p`.
5. Apply combined role overwrites (union of all member roles' allow masks, union of deny masks): **deny wins over allow within this layer**; if neither is set, inherit from step 4.
6. Apply the member-specific overwrite the same way; it is the most specific and always wins.
7. Pass. "No `VIEW_CHANNEL`" makes all other channel actions false (check `VIEW_CHANNEL` first).

Steps 4-6 differ from Discord in one deliberate place: Discord lets a role allow beat another role's deny, which makes "Muted" roles and deny-overwrites fragile. More specific layer wins; inside one layer deny wins (same as Cedar's forbid-over-permit). Private channels still work: deny `VIEW_CHANNEL` for `@everyone`, allow it on a role, or add a member allow.

### Write-time invariants (where escalation bugs live)
- Hierarchy: an actor may edit, assign or remove only roles strictly below their highest role, and may kick/ban/timeout only members whose highest role is below theirs. Owner is exempt and irremovable except by transfer.
- No grant beyond self: an actor cannot set a bit on a role, an overwrite allow, or a bot scope that the actor does not itself hold in that scope. `ADMIN` does not exempt from this (except owner).
- Editing a member overwrite requires `MANAGE_ROLES` (or `MANAGE_CHANNEL_PERMISSIONS`) and the permission being edited.
- Every mutation is one transaction: write row + bump `authz_epoch(server_id)` + append audit event `(actor, target, before, after)`. Cache keys include the epoch.
- Channel membership is derived: a member who cannot `VIEW_CHANNEL` is not subscribed and receives no events.

### Storage, caching, fleet
- Tables: `roles`, `member_roles`, `channel_overwrites`, `servers.authz_epoch`, `audit_log`. A snapshot for one member is 1 role query + 1 overwrite query, cached per `(server, user)` and invalidated by epoch; evaluate bit operations in memory.
- Permission changes are events on the normal event log, so clients and gateway caches converge without per-check requests.
- Fleet: each node evaluates locally from its replicated roles/overwrites/memberships; central never answers per-message. If central asserts a role binding, it carries the central version; stale nodes refuse to widen access without a matching version.

### Growth path
- v1 ships roles + overwrites only. Keep the public seam `Authz.check(principal, action, resource)` and `Authz.explain(...)` (returns winning rule path) from day one.
- Groups next (Zulip's lesson): make roles a special kind of group and let a permission value be `groupId`; overwrites can then target groups. Nested groups give team structure without new role types. Existing roles become system groups transactionally.
- ReBAC/SpiceDB/OpenFGA only if objects multiply beyond channel (per-file, per-thread, per-stream session, per-guest-channel grants). Tables are already relation-shaped: `(resource, relation, subject)`; migration is mechanical. SpiceDB needs Postgres/Cockroach/MySQL/Spanner; OpenFGA can use SQLite but is another service. Neither fits the one-binary, few-dependency goal for v1; both can sit behind the port later if an enterprise deployment needs reverse-index queries (`LookupResources`) or consistency tokens.
- Cedar/ABAC later as an outer layer of forbid guardrails for context rules (SSO attributes, IP allowlists, temporary guest grants), never as the storage of ordinary chat permissions. It needs the entity graph fed per request and returns allow/deny over policies.
- Bots/agents: a bot is a member with `kind=bot`; its effective bits = role permissions AND token scope bits. Same overwrite evaluation. Default bot template has no management bits.
- Streaming/sessions later: add resource type `stream_session` and relations `host`, `participant`, `invited`; a temporary relation with expiry covers "friends join".

## Evidence
- Discord permissions doc: guild base perms are union of `@everyone` + roles; `ADMIN` returns ALL; overwrites apply in 8 steps (everyone deny/allow, role deny/allow, member deny/allow) so allow beats deny across roles; owner gets ALL. https://docs.discord.com/developers/topics/permissions . Discord support confirms hierarchy affects who can act on whom, not channel outcomes; discord.js notes muted roles need channel overwrites or Timeout: https://discordjs.guide/popular-topics/permissions-extended and https://support.discord.com/hc/en-us/articles/214836687 .
- Slack: fixed workspace roles (Primary Owner, Owner, Admin, Member, guests, Channel Manager) plus per-channel membership; posting rights are a channel preference (`who_can_post`, `can_thread`), up to 100 named users. https://slack.com/help/articles/360018112273 , https://slack.com/help/articles/360004635551 , https://slack.com/help/articles/8328303095443 . App scopes are OAuth capabilities separate from a user's permissions; user tokens act as the user. https://docs.slack.dev/authentication/tokens . Lesson: understandable, but channel-level exceptions are thin; Channel Manager is worth copying as a per-channel role.
- Matrix: per-room `m.room.power_levels` maps integer thresholds per user and per event type (defaults: users 0, events 0, state 50, kick/ban/redact 50, invite 0; creator 100, or unbounded in room v12). https://github.com/matrix-org/matrix-spec/blob/main/data/event-schemas/schema/m.room.power_levels.yaml . Power events participate in state resolution v2, the main source of complexity: https://spec.matrix.org/latest/rooms/v2 . Lesson: one integer per action is compact, but there are no roles/groups, negative grants or channels inside a room; avoid per-object numeric levels.
- Zulip: permissions now attach to any combination of roles, groups and users, stored as a single group ID (regular group, role system group, or `role:everyone`/`role:nobody`); role changes move users between system groups transactionally; group-setting values allow `direct_members` + `direct_subgroups`. https://blog.zulip.com/2025/03/20/engineering-flexible-permissions , https://zulip.com/api/group-setting-values . Lesson: groups subsuming roles is the cleanest growth path from simple v1.
- Zanzibar: `object#relation@user` tuples, userset rewrite rules, zookies for consistency and the "new enemy problem". https://www.usenix.org/system/files/atc19-pang.pdf . OpenFGA exposes Check/Expand/Write/Read/Watch, stores in Postgres/MySQL/SQLite, supports conditions; SpiceDB adds ZedTokens and caveats. https://openfga.dev/docs/learn/zanzibar , https://authzed.com/docs/spicedb/concepts/zanzibar , https://authzed.com/docs/spicedb/concepts/consistency . Lesson: right model for per-object ACLs, too much machinery for v1.
- Cedar: default deny, forbid overrides permit, evaluation order independent, errors skip policy. https://docs.cedarpolicy.com/auth/authorization.html . Lesson: adopt the "forbid guardrail" rule in overwrite evaluation; skip the language until contextual ABAC is needed.

## Risks
- Deny-wins deviates from Discord. Document it in the UI and migration guide; test vectors in topic 07 must encode our rule, not Discord's.
- Caching stale permissions is the "new enemy" problem: removed members may still receive messages until cache epoch updates. Gate delivery on epoch/version at fan-out, not only at connect.
- 64-bit mask exhaustion or schema drift across fleet nodes. Reserve bits, preserve unknown bits, send mask as two words or blob with a schema version.
- `ADMIN` bypassing overwrites means admins can read every private channel; enterprises may want compliance admins without content access. Keep management bits separate from content bits and isolate the bypass in one function so it can be replaced by owner-only bypass plus an explicit content-admin role.
- Member overwrites become invisible exceptions. Add an "explain access" endpoint from `Authz.explain` and an audit view listing member overwrites.
- Groups and nested groups can cycle; when added, reject cycles on write and bound expansion depth.
