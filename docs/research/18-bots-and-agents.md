# 18 — Bots and agents: APIs, streaming, scopes, plugin model

## Recommendation

**Bots are first-class user accounts, out-of-process, using the same API as humans.**
No in-process plugin loader in v1; the single binary stays small.

1. **Identity.** A bot is a user row with `kind = bot`, own profile, owner, and
   membership/roles evaluated by the same permission engine as humans. It
   authenticates with a hashed bot token (`hb_` prefix), scoped per install and
   rotatable. Optional `app_id` so one app owns many bot users (Matrix
   appservice-style namespace) when fleets arrive.
2. **v1 surface.** Reuse the client gateway (WS) + REST with an event filter
   ("intents") derived from granted scopes, plus a **post-only incoming webhook**
   URL per channel for CI/alerting (Discord/Zulip incoming webhooks). Anything
   that reads or replies is a bot user.
3. **Streaming as a first-class lifecycle.** Define `message.draft` with
   `draft_id`, `append/finalize/cancel`: server coalesces deltas to ~1 update/s,
   clients animate, finalize writes the immutable message. Mirrors Slack
   `chat.startStream/appendStream/stopStream` and Telegram `sendMessageDraft`
   without their timeouts or edit-spam (Discord bots edit messages, ~5 edits/5s,
   UNVERIFIED community figure). Add a Stop button (Telegram `can_stop`) wired to
   a cancellation event for agent runs.
4. **Commands / interactions.** Slash commands deliver an interaction with a
   one-shot `interaction_token` (expires ~15 min like Discord) and a response
   message the same token can edit — good for long agent jobs.
5. **Outgoing events.** Signed HTTP POST webhooks (HMAC-SHA256 + timestamp +
   event id, retries with backoff, dedupe) for integrations that cannot hold a
   socket (Discord webhook events, Zulip outgoing webhooks). Validate signature,
   reject stale timestamps, allow-list egress to stop SSRF.
6. **Scopes.** Declarative app manifest (Slack style) listing scopes such as
   `messages.read`, `messages.write`, `commands`, `files.write`, `members.read`.
   Admin grants scopes on install; the resulting set clamps into the normal
   permission bitfield/overwrites. Start read-only/scoped, never "all".
7. **Agent bridge.** Expose Hearth itself as an **MCP server** (tools:
   `send_message`, `read_channel`, `search`, `react`, `create_thread`),
   authenticated as the bot user and permission-filtered. Bot runtimes can also
   consume external MCP servers over stdio or Streamable HTTP. MCP is JSON-RPC
   2.0 with tools/resources/prompts; the 2026-07-28 spec is stateless per
   request, so model it as an adapter, not a core dependency.
8. **Plugin model (later).** A "plugin" = a local sidecar process started by the
   server with a manifest (scopes, commands, events) and a stdio JSON-RPC or
   loopback WebSocket channel; optionally an MCP server. Blood already ships
   `pkg/jsonrpc`, `pkg/http`, `pkg/tls`, `pkg/ratelimit` (blood SKILL.md), so
   transport is cheap. Do **not** dlopen Blood/C plugins by default; Blood can
   emit `cdylib` but its ABI is not stable. WASM is a later option only if Blood
   gains a wasm target (UNVERIFIED).
9. **Limits and loop safety.** Per-bot token bucket + per-channel write cap +
   global per-install cap, `429` with `retry_after` (Discord/Telegram shape).
   Bots do not receive other bots' messages by default (Telegram rule), or get
   an explicit `bot.send` permission with a loop-depth guard. Cap message size
   (Discord 2000, Telegram 4096); chunk long agent answers.

## Evidence (per platform)

- **Discord** — Bot is a separate user account with a bot token; OAuth scopes (`bot`, `applications.commands`, …) and permission bitfields at guild and channel override level. Interactions arrive over Gateway or HTTP webhook events (Ed25519 `X-Signature-Ed25519` + timestamp); interaction token valid 15 min, responses are webhook edits. Limits: 50 HTTP req/s per bot global, per-route buckets via `X-RateLimit-Bucket` + `Retry-After`; 120 gateway events/60 s per connection. Incoming webhooks post into a channel with no bot.
  https://docs.discord.com/developers/platform/oauth2-and-permissions
  https://docs.discord.com/developers/platform/interactions
  https://docs.discord.com/developers/events/webhook-events
  https://docs.discord.com/developers/topics/rate-limits
  https://docs.discord.com/developers/events/gateway
- **Slack** — App manifest declares `bot_user`, `bot_events`, scopes, slash commands; granular scopes (`chat:write`, `channels:history`, `im:history`). Events API: 30,000 deliveries/workspace/app/60 min, overflow signalled by `app_rate_limited`; Web API tiered per method (e.g. Tier 2 20+/min). Agent streaming: `chat.startStream` + `chat.appendStream` + `chat.stopStream`, open max 10 min, auto-finalized, `chat:write` scope; recommended only when the answer finishes well inside 10 min.
  https://docs.slack.dev/reference/app-manifest
  https://docs.slack.dev/apis/events-api
  https://docs.slack.dev/apis/web-api/rate-limits
  https://docs.slack.dev/reference/methods/chat.startStream
  https://docs.slack.dev/ai/developing-ai-apps
- **Telegram** — Bot token from BotFather. `getUpdates` long-polling (`offset`, `limit<=100`, `timeout`) or `setWebhook` (HTTPS, ports 443/80/88/8443, optional `secret_token` header) — mutually exclusive; updates kept max 24 h. Limits: avoid >1 msg/s per chat, 20 msgs/min per group, ~30 msgs/s broadcast (Paid Broadcasts up to 1000/s). Bots never see other bots' messages. `sendMessageDraft` (Bot API 9.3) streams an ephemeral 30 s draft to private chats with `draft_id`; must finish with `sendMessage`; `can_stop` sends `stopped_message_generation`.
  https://core.telegram.org/bots/api
  https://core.telegram.org/bots/faq
  https://core.telegram.org/bots/webhooks
  https://core.telegram.org/bots/api-changelog
- **Matrix** — Plain bot = ordinary user + access token + `/sync` (works with E2EE via SDKs). Application Service = admin-registered `registration.yaml` (`as_token`, `hs_token`, `sender_localpart`, exclusive `users`/`aliases` regex namespaces, `url`); homeserver pushes events to `PUT /_matrix/app/v1/transactions/{txnId}` with `Authorization: Bearer hs_token`; can act as any namespace user via `user_id=` identity assertion; appservices exempt from rate limits by default (`rate_limited: false`). E2EE for appservices is hard: MSC3202/MSC4203 still unmerged (as of 2026).
  https://spec.matrix.org/latest/application-service-api
  https://docs.mau.fi/bridges/general/registering-appservices.html
  https://skyao.net/learning-ai-agent-protocol/ui/matrix/bots
- **Zulip** — Bot is a special user with name/avatar/email/bot type/API key; HTTP Basic auth. Three types bound permissions: *Generic* (normal user breadth), *Incoming webhook* (send only), *Outgoing webhook* (generic + POST on mention or DM only, signed by fixed `token`). Payload can be Zulip or Slack-compatible format.
  https://zulip.com/help/bots-overview
  https://zulip.com/help/outgoing-webhooks
  https://zulip.com/api/outgoing-webhook-payload
- **MCP** — JSON-RPC 2.0, client-host-server architecture; servers expose tools (model-controlled), resources (app-controlled), prompts (user-controlled); transports stdio and HTTP. The 2026-07-28 revision is stateless per request (version + capabilities on each request), adds multi-round-trip requests; sampling/roots/logging deprecated.
  https://modelcontextprotocol.io/specification/2026-07-28/architecture
  https://modelcontextprotocol.io/specification/2026-07-28/basic
  https://modelcontextprotocol.io/specification/2026-07-28/server
- **Plugin isolation** — in-process < scripting/WASM ~10–100 µs < sidecar ~50–200 µs < webhook ~10–500 ms. A Wasm sandbox protects host memory and syscalls, not abuse of granted host APIs.
  https://temps.sh/blog/how-to-build-plugin-system-for-your-platform
  https://safeguard.sh/resources/blog/what-does-a-webassembly-plugin-sandbox-not-protect-you-from

## Risks and open questions

- **SSRF/replay on outgoing webhooks** — sign requests, timestamp window, event id dedupe, allow-list egress, cap payload size (OWASP webhook sheet): https://cheatsheetseries.owasp.org/cheatsheets/Webhook_Security_Cheat_Sheet.html
- **Streaming edit storms** — per-token edits hit limits and flood the event log; coalesce server-side and keep drafts non-persistent.
- **Bot-to-bot loops** — default deny bot→bot event delivery; explicit scope + depth cap.
- **Scope creep** — manifest scopes checked at every send; admin consent UI; token rotation and revocation from day one.
- **Later E2EE** — server-side bots cannot read encrypted channels (Matrix appservice E2EE still unsolved); decide bot-visible DM policy before encrypting DMs.
- **MCP churn** — spec evolves fast (2026-07-28 stateless), so keep it behind a port. UNVERIFIED: whether Blood has a WebAssembly target; in-process plugins are not recommended either way.
