# 21 Security threat model for a self-hosted chat server

## Recommendation

Assume the binary is exposed directly to the internet with no WAF, no CDN and no security team. The native client removes browser DOM XSS, but the server still has the two failure modes that keep hitting self-hosted chat: **server-side fetches of attacker URLs** and **unbounded work per request**. Do not ship link previews in v1. Put one hardened egress fetcher port behind a config flag; every other feature must not fetch arbitrary URLs. Treat media, native-client rich text, tokens and moderation as separate trust boundaries. The operator is trusted and can read all data (no E2EE yet); say so in the UI and never log message content or tokens.

### v1 checklist (P0 before first deploy)

1. **Transport and bootstrap**: TLS only, HSTS; bind plain HTTP to localhost behind a proxy or terminate TLS in-process. First-admin is a one-time random bootstrap token printed once to the terminal; no default password. Startup fails closed if the admin secret or DB permissions are wrong.
2. **Session tokens**: 256-bit random opaque tokens; store only a SHA-256 hash server-side; send in `Authorization` or the first WebSocket frame, never in a URL query (URLs land in access logs, proxy logs and history). Rotate on privilege change, list devices, revoke one or all. Redact tokens from errors and logs.
3. **Authorization on every path**: check channel membership and role permission on each HTTP read/write and each WebSocket subscription/send; never trust client-supplied user, channel, role or message IDs for access; return 404 rather than 403 where existence is sensitive. Bot tokens get explicit scopes.
4. **Hard resource limits**: per-IP and total connection caps, max frame/message/header/body size, JSON nesting depth, upload size and per-user quota, read/write/idle timeouts, bounded per-session outbound queues with slow-consumer disconnect, and rate limits on login, invites, DMs, messages, uploads and reports. Reject new work under overload; never allocate proportional to an untrusted length header. Mattermost shipped an unauthenticated login-rate-limit DoS (CVE-2026-26233).
5. **Link previews OFF by default**: Rocket.Chat and Synapse have both been bypassed repeatedly by DNS resolution, redirects, oEmbed/image sub-URLs, and DNS rebinding. If enabled later: HTTPS only; resolve DNS once, reject loopback/private/link-local/unique-local/multicast/metadata ranges in IPv4 and IPv6 (including mapped/encoded forms); connect to the checked IP or re-check on socket connect; re-validate every redirect or follow none; reject credentials in URLs and non-80/443 ports; cap time, bytes and content type; parse no HTML on the server; run without cloud metadata credentials.
6. **Media**: random unguessable IDs, auth-gated download; allowlist raster types (PNG/JPEG/GIF/WebP); never serve SVG, HTML or XML inline — force `Content-Disposition: attachment` for anything not a known raster and send `X-Content-Type-Options: nosniff`. Cap declared and decoded dimensions/pixels and decode time (image decompression bombs are a known matrix-media-repo bug). Client does not auto-fetch external images or remote media; proxy or click-to-load.
7. **Native client rendering**: store and render rich text as a validated structure, not raw HTML; never embed a WebView for message content. Allowlist link schemes (`https`, `http`, `mailto`), show the real destination, and pass links to the OS browser via a fixed API, never to a shell. Strip control characters and bound nesting/length. Video/embed players are allowlisted, click-to-play and isolated (Discord's 2020 desktop RCE chained an embed iframe XSS with Electron settings).
8. **Token storage on the client**: OS keyring when available, else mode-0600 file; never in chat exports, logs or crash dumps; show active devices with revoke. Native apps still fall to info-stealers that patch local files or scrape tokens.
9. **Moderation minimum**: ban/kick/timeout, message delete/redact, report-to-admin, audit log of admin actions; expiring/rate-limited invites and a new-account posting throttle against raids; published rules and abuse contact; retention/backup policy. Illegal-content handling (e.g. US 18 U.S.C. 2258A reporting for providers) is jurisdiction-dependent; UNVERIFIED for Hearth operators, get legal advice before public launch.
10. **Operations**: config/secrets mode 0600, encrypted mode-0600 backups, no message bodies or raw tokens in logs, minimize IP retention, systemd sandboxing, and a private vulnerability-disclosure contact. Avoid logging IPs to third-party telemetry entirely.

### P1, after v1

- Hardened link-preview worker as an isolated port with allowlist and egress firewall; no previews for DMs from untrusted users.
- Media proxy/cache for the future fleet; chunked upload caps; thumbnailer in a restricted worker.
- Bot permissions/scopes, webhook HMAC signatures, replay protection and per-bot rate limits.
- Federation/fleet peer protocol only with an explicit trust list (mTLS and signed events), strict event size/range validation (Synapse CVE-2025-30355 was a `depth` field range bug exploited in the wild), no recursive server-to-server fetches, and per-peer quotas.

## Evidence

- Rocket.Chat link-preview SSRF via hostname resolving to a LAN IP, no IP check after DNS resolution: https://hackerone.com/reports/3393664
- Rocket.Chat SSRF via redirect destination not re-validated: https://hackerone.com/reports/3383079
- Rocket.Chat SSRF via DNS rebinding against `checkUrlForSsrf`, bypassing the CVE-2024-39713 fix: https://hackerone.com/reports/3473145
- 2016 Rocket.Chat preview SSRF walked around ignored-host list with wildcard DNS and redirects, reached local services: https://patternsdynamics.com/post/rocketchat-ssrf/
- Synapse preview deny-list bypass through discovered oEmbed/image URLs (CVE-2023-32683): https://github.com/advisories/GHSA-98px-6486-j7qc
- Synapse default preview IP blacklist ranges (private, loopback, link-local, CGNAT, documentation, multicast, IPv6 equivalents): https://matrix-org.github.io/synapse/latest/usage/configuration/config_documentation.html
- Synapse unauthenticated remote-media disk-fill DoS (CVE-2024-37302) and unauthenticated media planting (CVE-2024-37303): https://github.com/advisories/GHSA-4mhg-xv73-xq2x and https://github.com/element-hq/synapse/security/advisories/GHSA-gjgr-7834-rhxr
- Synapse remote-media path traversal (GHSA-3hfw-x7gx-437c): https://github.com/element-hq/synapse/security/advisories/GHSA-3hfw-x7gx-437c
- Synapse federation DoS via malformed event field, exploited in the wild (CVE-2025-30355): https://github.com/advisories/GHSA-v56r-hwv5-mxg6
- matrix-media-repo image bomb (small file, huge decoded image): https://www.cve.org/CVERecord?id=CVE-2021-29453
- Mattermost login requests not rate-limited; unauthenticated HTTP/2 single-packet crash (CVE-2026-26233): https://github.com/advisories/GHSA-247x-7qw8-fp98
- Discord desktop RCE chain: embed iframe XSS + missing Electron `contextIsolation` + navigation bypass: https://mksben.l0.cm/2020/10/discord-desktop-rce.html
- Element Web/Desktop XSS in HTML chat export via unsanitised filenames/MXIDs and no CSP: https://github.com/element-hq/element-web/security/advisories/GHSA-wqmv-r2qj-2j9p
- Element Web HTML injection via homeserver-controlled home page (CVE-2026-55850): https://nvd.nist.gov/vuln/detail/cve-2026-55850
- Tokens in WebSocket query strings leak into access/proxy logs and history; use header or first-frame auth: https://cheatsheetseries.owasp.org/cheatsheets/WebSocket_Security_Cheat_Sheet.html and https://websocket.org/guides/authentication/
- Uploaded SVG served inline executes script; serve `Content-Disposition: attachment` (phpBB report): https://hackerone.com/reports/3606773
- Discord token stealers and client patching show local token theft is a practical threat: https://www.bleepingcomputer.com/news/security/discord-turned-into-an-account-stealer-by-updated-malware/ and https://www.trendmicro.com/en_us/research/23/e/info-stealer-abusing-codespaces-puts-discord-users--data-at-risk.html
- US provider reporting duty for CSAM (18 U.S.C. 2258A / NCMEC CyberTipline): https://www.missingkids.org/cybertiplinedata ; scope and non-US obligations UNVERIFIED.

## Risks

- Link previews are the single most reliable SSRF source in self-hosted chat; every checked codebase had a bypass. Keep them disabled until an isolated fetcher exists and is tested against DNS rebinding and redirects.
- Native rendering avoids XSS but moves risk to markdown/rich-text parsers, image/video decoders, URL handlers and clipboard/export features; treat all message content as attacker-controlled bytes.
- A single self-hosted operator holds plaintext, backups and logs. Encryption at rest and access controls protect against outsiders, not the admin; do not market it as private from the operator.
- Rate limits in one process are themselves a DoS target and are weak behind NAT or proxies; require explicit trusted-proxy configuration or per-token limits, and test overload behavior.
- Moderation is human and small-team; without reports, redaction and retention the first illegal or abusive content incident becomes an operator legal problem and a hosting-provider shutdown.
- Expanding to a fleet or federation widens the trust boundary to every peer's events and media. Do not expose peer ports or arbitrary remote fetches until allowlisting, mTLS, strict parsing and per-peer quotas exist.
