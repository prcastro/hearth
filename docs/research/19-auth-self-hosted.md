# 19 Authentication for self-hosted

## Recommendation

**v1: local accounts with Argon2id, opaque per-device session tokens, invite-only
registration, a setup token printed by the server for the first admin, and an
identity port that OIDC (and later SAML via a broker) can plug into.**

- **Passwords:** Argon2id, PHC string `$argon2id$v=19$m=19456,t=2,p=1$salt$tag`,
  16-byte random salt, 32-byte tag (OWASP minimum). Store the PHC string, so
  parameters are per hash and can be raised; rehash on successful login when
  below current targets. Unknown user = verify against a fixed dummy hash (same
  params) to close the timing/enumeration oracle. No composition rules; allow
  passphrases (NIST 800-63B); cap input bytes only to bound work (e.g. 1024).
  Password reset v1 = admin/CLI-issued one-time reset token, because SMTP is
  not assumed.
- **Password port:** `PasswordHasher` port with `hash(password) -> phc_str` and
  `verify(password, phc_str) -> bool`. Default adapter uses Blood
  `std.crypto.argon2id_into` / `argon2id`. Fallback adapter: libsodium
  `crypto_pwhash_str` via FFI if pure-Blood Argon2 tests/audit or speed fail.
  Argon2id parameter validation caps `mem_kib`/`iterations` before calling.
- **Sessions:** do not use JWTs for v1. Issue a 32-byte CSPRNG opaque token
  (base64url, 256 bits), return it once; store only SHA-256 (or
  HMAC-SHA-256 under a server pepper) in `sessions.token_hash`. One row per
  device/session: `id, user_id, token_hash, device_label, created_at,
  last_seen_at, expires_at, revoked_at`. Idle expiry sliding (e.g. 30 days),
  absolute expiry (e.g. 180 days), rotate on refresh with old-token reuse
  detection that revokes the session family, revoke on logout, password
  change, user disable. Require TLS for token transport; native client stores
  token in OS keyring, never in logs.
- **Device lists:** same `sessions` table powers a "signed-in devices" view with
  per-session and revoke-all actions. Label is display-only, never trusted for
  auth.
- **First-admin bootstrap:** while user count is 0, server generates one random
  setup token per start, logs it to stdout/journal (only SHA-256 kept in
  memory), TTL ~24 h. `POST /setup` requires token + admin name + password,
  claims the token atomically before creating the user, then permanently
  disables setup. Alternative/extra: local CLI `hearth user create --admin`
  using a local admin channel. Never let the first web visitor become admin.
- **Invites:** default registration closed. Admin creates invite tokens (32
  random bytes, SHA-256 stored, plaintext shown once). Fields: role, optional
  `max_uses` (default 1), `expires_at` (default 7 days), `revoked_at`,
  `consumed_by`. Redeem in one transaction (`UPDATE ... WHERE
  consumed_count < max_uses AND expires_at > now() RETURNING`), then create
  user + membership. Put token in URL fragment (`/invite#token`) or POST body
  so it stays out of logs/Referer. Re-invite mints a new token and revokes the
  old.
- **Future identity:** `identities(user_id, provider, issuer, subject, email,
  created_at)` table and `IdentityProvider` port now; add OIDC later as an
  authorization-code + PKCE client (server callback for web, loopback
  `127.0.0.1:<random port>` for native per RFC 8252, always PKCE; validate
  `iss`, `aud`, `exp`, `nonce`). SAML 2.0 only on enterprise demand, preferably
  via an OIDC-bridging IdP/proxy (Dex/Keycloak/Authentik) rather than writing
  XML-DSig; SCIM only if enterprise fleet needs provisioning. Do not build
  OIDC/SAML in v1.

## Evidence

- OWASP Password Storage Cheat Sheet (minimum: Argon2id m=19456 KiB, t=2, p=1;
  alternatives t/m trade-offs; scrypt N=2^17,r=8,p=1; PBKDF2 600k only for
  FIPS; bcrypt legacy/72-byte limit):
  https://cheatsheetseries.owasp.org/cheatsheets/Password_Storage_Cheat_Sheet.html
- OWASP Session Management (random tokens, ≥128 bits, prefer ≥160; store
  one-way verifier / split identifier+secret; constant-time compare):
  https://cheatsheetseries.owasp.org/cheatsheets/Session_Management_Cheat_Sheet
- OAuth 2.0 Security BCP RFC 9700 (refresh token rotation; reuse indication):
  https://www.ietf.org/rfc/rfc9700.html
- OWASP Authentication Cheat Sheet (generic errors; no enumeration):
  https://cheatsheetseries.owasp.org/cheatsheets/Authentication_Cheat_Sheet.html
  and Forgot Password Cheat Sheet (single-use tokens, hashed at rest, uniform
  replies, rate limits):
  https://cheatsheetseries.owasp.org/cheatsheets/Forgot_Password_Cheat_Sheet.html
- First-admin pattern matching common practice (setup token logged, used
  synchronously before admin creation): e.g.
  https://github.com/Fahrner-Labs/dive_hub/blob/main/docs/decisions/0012-invitations-and-admin-bootstrap.md
- Invite atomic claim / hashed token / fragment URL example (secondary source;
  matches OWASP token storage guidance):
  https://github.com/Silo-Server/silo-server/blob/main/docs/architecture/invitations-onboarding.md
- Mattermost/Rocket.Chat/Synapse defaults: registration closed or invite/secret
  URL; first account becomes admin; Synapse `registration_shared_secret`
  grants admin registration and should be removed after bootstrap:
  https://docs.rocket.chat/docs/secure-sign-up-and-sign-in ,
  https://docs.mattermost.com/configure/authentication-configuration-settings ,
  https://matrix-org.github.io/synapse/latest/usage/configuration/config_documentation.html
- Native OIDC loopback + PKCE: RFC 8252 https://www.rfc-editor.org/rfc/rfc8252.html
  and https://www.keycloak.org/securing-apps/oidc-layers
- SAML is XML/Sig complexity; OIDC first for new/native apps, SAML for
  enterprise demand; SCIM for deprovisioning:
  https://learn.microsoft.com/en-us/entra/identity/enterprise-apps/saml-vs-oidc-decision-guide
- Blood 0.0.25 has `std.crypto/argon2.blood` (`argon2id`, `argon2id_into`,
  `Argon2Params` at lines 139, 151, 710, 729, 747, 767; module doc says "EARLY
  PRE-ALPHA and UNAUDITED. Do not use in production"), `scrypt.blood`
  (`ScryptParams.owasp()` = log_n 15, r 8, p 3 at line 159, one OWASP-listed
  equal-cost row), `pbkdf2.blood` (SHA-256/512/SHA-1), `hmac.blood`,
  `sha256.blood`, `ed25519.blood`, `x25519.blood`, `secret.blood` (zeroizing
  `Secret<T>`), and `std.sys.Random` capability. No bcrypt in std. No password
  hashing wrapper; own PHC encode/decode.
- Timing: OWASP-min Argon2id measured ~19–32 ms per hash on 2026 hardware in
  several independent posts (e.g. https://patotski.com/blog/argon2-vs-bcrypt-vs-scrypt,
  https://sudosecurity.org/password-hashing-php-python-node). Blood std.crypto
  speed **UNVERIFIED** here — see topic 39 spike.
- Rate limit login/invite/setup by account + source IP; lockout must not let an
  attacker block a victim (OWASP Forgot Password / Authentication guidance).

## Risks

- **Do not trust Blood Argon2 in production unmeasured/unaudited**: its own
  docs say early pre-alpha unaudited. Verify RFC 9106 test vectors, run topic
  39 benchmark, and keep the port swappable (libsodium FFI) before shipping.
- **Memory DoS**: 19 MiB per concurrent Argon2 hash; bound concurrent hashes
  with a semaphore/queue and rate-limit login attempts, or an attacker can
  exhaust small-server RAM. Use the lower-memory OWASP rows if constrained.
- **No email/SMTP by default**: no self-service recovery; admin/CLI reset or single-use short-TTL reset link needed.
- **Token leakage**: logs, crash dumps, URL queries. Use headers/body/fragments, never log tokens, hash at rest.
- **Bootstrap race**: non-atomic setup claim lets the first visitor hijack a
  fresh server; keep host firewalled during first-run if possible.
- **OIDC/SAML scope creep**: XML canonicalization/signature validation and
  account linking are where bugs live; keep v1 local-only and use a broker for
  SAML. SSO without SCIM leaves disabled users with sessions — deactivate on
  IdP claims or plan SCIM later.
