# 07 Discord permission evaluation in exact detail

## Recommendation

Copy Discord's overall shape: server roles unioned into a base mask, one per-channel overwrite layer, owner/`ADMINISTRATOR` short-circuit, read-time timeout mask, and a separate strict role hierarchy for mutations. Implement it as one pure Blood function with an `explain(member, action, channel)` result, and fix Discord's footguns on write.

- **Evaluator:** start from `role(@everyone).permissions | OR(member roles)`. If owner or base has `ADMINISTRATOR`, return all bits and skip overwrites. Apply `@everyone` overwrite deny then allow, all matching role overwrites deny then allow, then member overwrite deny then allow.
- **Deliberate divergence from Discord:** inside the role layer use deny-wins, and inside the member layer deny-wins (topic 06). Discord lets any role allow beat any role deny; that breaks muted roles and surprises users. Keep Discord's order everywhere else and keep both vector sets as golden tests.
- **Only channel-scoped bits in overwrites:** reject or ignore `ADMINISTRATOR` and guild-only bits in channel overwrites. Discord accepts them; `ADMINISTRATOR` then appears in the computed bitfield ([#640](https://github.com/discord/discord-api-docs/issues/640)). Store allow/deny disjoint.
- **Implicit rules are checks, not bits:** `VIEW_CHANNEL` gates every channel action; `SEND_MESSAGES` gates `MENTION_EVERYONE`, attachments, embeds and TTS; `CONNECT` gates voice actions. Evaluate them in `can(action)`, never by testing one raw bit.
- **Hierarchy is a second layer (writes only):** roles ordered by `(position, id)`; actor may edit/assign/remove roles strictly below their highest role, may act on members strictly below it, and may only grant bits they hold in that scope. Owner is exempt and untargetable. `ADMINISTRATOR` bypasses channel checks, never hierarchy or timeout-to-admin.
- **Bots are not a bypass:** a bot acting for a user must satisfy the user's checks and hierarchy as well as its own (`confused deputy`: CVE-2026-47169, CVE-2026-47197, Orbis auto-role writeup). A bot may never grant more than its own effective ceiling.
- **Timeouts:** one timestamp on membership; active timeout masks the computed channel mask to `VIEW_CHANNEL | READ_MESSAGE_HISTORY`, except owner or base `ADMINISTRATOR`. Max 28 days; never mutate roles for it.
- **Threads/categories:** threads inherit the parent channel's computed result except `SEND_MESSAGES`, replaced by `SEND_MESSAGES_IN_THREADS`; private threads also need membership or `MANAGE_THREADS`. Categories are copied overwrites, not runtime inheritance: a synced child copies the parent array; editing the child desyncs it.

## Exact Discord algorithm (source: official docs)

```
ALL = all permission bits
if owner: return ALL
base = permissions(@everyone) | OR(permissions(r) for r in member.roles)
if base & ADMINISTRATOR: return ALL
p = base
eo = overwrite(guild.id, role)                 # @everyone overwrite
if eo: p = (p & ~eo.deny) | eo.allow
ra = OR(ow.allow for role overwrites of member roles)
rd = OR(ow.deny  for role overwrites of member roles)
p = (p & ~rd) | ra
mo = overwrite(member.user_id, member)         # member-specific overwrite
if mo: p = (p & ~mo.deny) | mo.allow
if timed_out(member) and not (owner or base & ADMINISTRATOR):
    p = p & (VIEW_CHANNEL | READ_MESSAGE_HISTORY)
return p
```

- The 8 documented steps are: base `@everyone`, base role allows, `@everyone` deny, `@everyone` allow, role denies, role allows, member deny, member allow. Later steps win; role hierarchy order does not affect overwrites ([permissions docs](https://docs.discord.com/developers/topics/permissions#permission-overwrites)).
- Within one overwrite, deny is applied then allow, so a bit present in both `allow` and `deny` ends **allowed**; the API accepts duplicate bits ([#2527](https://github.com/discord/discord-api-docs/issues/2527)). JDA had a real bug leaving duplicates and failing to deny ([JDA #767](https://github.com/DV8FromTheWorld/JDA/issues/767)).
- Hierarchy: highest role = greatest `(position, id)`; ties sort by ascending id ([Userdoccers](https://docs.discord.food/topics/permissions#permission-hierarchy)). Positions are not used for permission resolution, only for hierarchy checks.
- Hierarchy checks Discord enforces: assign/edit/sort roles strictly below own highest; edit role may only grant permissions actor has; kick, ban, edit nickname only targets strictly below actor's highest; timeout additionally returns 403 for owner or any target with `ADMINISTRATOR`. Managed/integration roles cannot be assigned/removed. Owner immutable. Guild-wide 2FA gate applies to elevated bits.
- Timeout: "temporarily lose all permissions except `VIEW_CHANNEL` and `READ_MESSAGE_HISTORY`"; owners and `ADMINISTRATOR` exempt ([permissions docs](https://docs.discord.com/developers/topics/permissions#permissions-for-timed-out-members)). Quarantined members also keep `CHANGE_NICKNAME` ([Userdoccers](https://docs.discord.food/topics/permissions#permissions-for-timed-out/quarantined-members)).
- Explicitly returned permissions exclude implicit ones ([channel docs](https://docs.discord.com/developers/resources/channel)); clients must apply implicit logic themselves.
- Permission values are serialized as decimal strings (API v8+) and need at least 64-bit unsigned arithmetic; 53 bits are in use, so JS numbers are unsafe ([discord.js guide](https://discordjs.guide/legacy/popular-topics/permissions-extended)).

## Known footguns and escalation bugs

- **Manage Roles in a channel overwrite is a superpower.** Guild-level `MANAGE_ROLES` lets you edit an overwrite only for permissions you hold; an explicit channel `MANAGE_ROLES` overwrite lets you set **any** channel permission and edit overwrites for roles/users above you. Discord closed this as intended ([#6798](https://github.com/discord/discord-api-docs/issues/6798)). A 2021 hotfix added validation to channel creation after an escalation report ([#2522](https://github.com/discord/discord-api-docs/issues/2522)).
- **Admin bit in an overwrite is accepted.** `allow: ADMINISTRATOR` on a channel shows bit 8 in computed permissions although it has no real effect per the reporter; Discord's own docs' admin check runs before overwrites ([#640](https://github.com/discord/discord-api-docs/issues/640)).
- **Role allow beats role deny, regardless of position.** One allow overwrite on any low role defeats a high "Muted" role's deny. Only a member deny reliably blocks one user ([discord.js guide](https://discordjs.guide/legacy/popular-topics/permissions-extended), [issue #2067](https://github.com/discord/discord-api-docs/issues/2067)).
- **Base permissions cannot be denied by roles.** Guild-level roles only OR together; unchecking on one role does nothing while another grants it. Channel overwrite is the only denial point.
- **Administrator does not skip hierarchy.** It cannot assign/act on a role at or above its own position; it only bypasses overwrites. Timeout is stricter: no one can time out the owner or an `ADMINISTRATOR` even from above.
- **Returned bits lie about effective permission.** A member can have `SEND_MESSAGES` set with `VIEW_CHANNEL` denied; the API still returns the raw bit. Same for `MENTION_EVERYONE`, `ATTACH_FILES`, `EMBED_LINKS`, and voice actions without `CONNECT`.
- **Connected voice reveals a channel.** Discord defines channel visibility as `VIEW_CHANNEL` **or** being connected to a voice channel, and categories visible if any child is visible. This is an intentional leak to account for in `Authz.explain`.
- **ManageRoles grants roles whose permissions the actor lacks.** Support says roles can only be granted permissions the actor has; invite `role_ids` explicitly rejects roles with higher permissions than the sender, while `Modify Guild Member` role assignment is documented only by position. Treat existing-role assignment to a role whose bits exceed the actor's as a risk; require subset in Hearth.
- **Category sync is copy, not inheritance.** A synced child only matches while its overwrite array equals the category's; a child edit silently stops future category propagation. Opening a category can expose an unedited child before the exception is applied.
- **Threads inherit unexpectedly.** `SEND_MESSAGES` is not inherited in threads; even a mentioned/added user needs parent `VIEW_CHANNEL`.
- **Bot-only checks are a confused-deputy bug.** Real cases: a bot checked its own `ManageRoles`/`ManageGuild` but not the invoking user's hierarchy ([Orbis](https://orbisappsec.com/blog/discord-bot-auto-role-cwe-269-privilege-escalation-via-role-position), [CVE-2026-47197](https://www.sentinelone.com/vulnerability-database/cve-2026-47197/)); another let `Manage Server` configure auto-role to grant `ADMINISTRATOR` ([CVE-2026-47169](https://www.cve.org/CVERecord?id=CVE-2026-47169)). Re-evaluate at write time, not only when a dialog opens.

## Test vectors

Shorthand: `V=VIEW_CHANNEL(0x400)`, `S=SEND_MESSAGES(0x800)`, `R=READ_MESSAGE_HISTORY(0x10000)`, `C=CONNECT(0x100000)`, `M=MANAGE_ROLES(0x10000000)`, `A=ADMINISTRATOR(0x8)`. `E` = `@everyone` (position 0), `P1`/`P5`/`P10` roles at positions 1/5/10. Expected results are the final bitfield unless noted `effective`.

| # | Setup | Discord result | Hearth rule / notes |
| - | ----- | -------------- | ------------------- |
| 1 | `E={S}`, `P1={V}`, `P5={S}`; no overwrites | `V|S` | Same: base is union |
| 2 | `E={V,S}`, member has `P1={}`; no overwrites | `V|S` | Same: no server-wide deny |
| 3 | Base `{S}`; channel `E` deny `S`; channel `P1` allow `S` | `S` | Same: role allow after `E` deny |
| 4 | Base `{S}`; channel `P10` deny `S`; channel `P1` allow `S` | `S` | Discord ignores hierarchy; Hearth deny-wins => none |
| 5 | Base `{}`; one role overwrite has allow `S` and deny `S` | `S` | Reject duplicate bits on write; Hearth deny-wins => none |
| 6 | Base `{V}`; channel `P1` allow `V`; member deny `V` | none | Same: member deny last |
| 7 | Base `{}`; channel `E` deny `V`; `P1` deny `V`; member allow `V` | `V` | Same: member allow last |
| 8 | `P1={A}`; base admin; member deny `V` on channel | `ALL` (V allowed) | Same: admin skips overwrites |
| 9 | Base `{V}`; channel `P1` allow `A`; channel `E` deny `V` | bitfield has `A` (#640); real meaning ambiguous | Reject `A` in overwrite; output `{V}` or none per E deny |
| 10 | Base `{V,S,R}`; timeout active; no overwrites | `V|R` | Same: mask, not role mutation |
| 11 | Base `{S}`; channel `E` deny `V`; timeout active | none | Timeout does not grant `V`/`R`; mask after evaluation |
| 12 | Owner or base `A`; timeout active | unaffected / `ALL` | Same; timeout API on them is 403 |
| 13 | Actor highest `P5`, has `M`; target role at position 5 | deny (equal is not lower) | Same; strict `>` |
| 14 | Actor `P15` with `Ban`; target holds `A` at position 10 | kick/ban allowed; timeout 403 | Same; timeout has extra owner/admin guard |
| 15 | Actor has guild `M`, no channel `M` overwrite; sets own overwrite allow `M` | denied unless `A` or explicit channel `M` overwrite | Hearth: forbid editing own/higher overwrite; require actor bits in scope |
| 16 | Actor has channel `M` overwrite; sets self allow `MANAGE_CHANNELS` | allowed by Discord (#6798) | Hearth: deny; separate overwrite capability, no self-grant |
| 17 | Invite `role_ids` includes role with bits actor lacks | denied | Require target role perms subset of actor perms |
| 18 | Final raw `{S}` but `V` absent; or `{S,MENTION_EVERYONE}` without `S` | `effective send = false` / mention false | Same: implicit checks |
| 19 | Thread parent has `{V,S}`; thread adds no `SEND_MESSAGES_IN_THREADS` | thread send false | Same; requires parent `V` |
| 20 | Category `E` deny `V`; child copies array; another child has different array | copied child `V` denied; desynced child unaffected | Same: store per-channel arrays, version sync flag |
| 21 | Base `{V,C}`; channel deny `C`; member is connected to that voice channel | `C` false; channel still visible via connected exception | Keep visibility separate from join; decide explicitly |
| 22 | Roles at equal position 5, ids 90 and 100; actor highest is 90, target role 100 | deny (100 sorts higher) | Use `(position, id)` sort consistently |

## Risks

- **Escalation surface is write-time:** a Manage Roles channel overwrite, self-editing overwrites, and bots acting as confused deputies are the realistic admin-takeover paths. Put every mutation through one guard and test vectors 13-17.
- **Divergence cost:** Hearth's deny-wins inside role layer differs from Discord; document it in the permission editor so Discord users are not surprised. Keep both expected results in the golden test table.
- **Admin bit in overwrites:** if ignored only in evaluation but still stored, another implementation may treat bit 8 as admin. Reject on write and mask on read.
- **Stale authorization:** cache permissions by `authz_epoch(server)`; a role removal or timeout must invalidate subscriptions and fan-out at message delivery, not only at connect.
- **Not verified:** exact timeout tie at equal role position; whether `Modify Guild Member` rejects assigning an existing role whose permissions exceed the actor's; server-side meaning of an `ADMINISTRATOR` channel overwrite beyond the reported bitfield. Test these against a live Discord server before claiming parity.
