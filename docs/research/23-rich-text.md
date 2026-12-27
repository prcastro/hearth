# 23 Rich text

## Recommendation

**Store markdown source in a restricted GFM dialect (`hearth-md.v1`), and have the server
parse it at write time into a versioned block-JSON AST (`hearth.doc.v1`) that is cached and
served to clients. Clients render the AST only and never parse markdown.** Source stays the
editable, bot-friendly text; the AST is the unambiguous, safe render tree (the role HTML
plays in Matrix, without HTML).

Why this hybrid over the alternatives:
- **CommonMark/GFM alone, client-parsed**: two clients can disagree; every client duplicates a
  parser; mentions/attachments depend on conventions. GFM is the best editable base and is
  already implemented in Blood (`pkg/md`).
- **Slack mrkdwn**: not Markdown (`*bold*`, `_italic_`, no list syntax, no tables, `<...>`
  control chars), and Slack itself now says structured `rich_text` blocks are preferred over
  mrkdwn and are what its composer produces. Copying it buys nothing.
- **Discord markdown**: familiar but subtly incompatible (`__` underline vs CommonMark bold,
  `||spoilers||` vs table pipes, `-#` subtext, `>>>` whole-message quote). Avoid.
- **Block JSON only** (Slack rich_text/ProseMirror): unambiguous and easy to render, but
  verbose, awkward for bots, plain-text editing and diffs, and schema migrations become
  mandatory for every old message. Keep it as the *derived* wire format, not the authority.
- **Stored HTML** (Matrix `formatted_body`): needs an HTML sanitizer on every client and
  permits ~38 tags with an attribute allowlist; wasted attack surface for a native client.
  We store no HTML and never pass raw HTML through.

### Stored fields per message (reserve in v1)
- `body_src`: UTF-8 source, max 16 KiB (server-enforced; parser has its own node caps).
- `body_format`: `"hearth-md.v1"`.
- `body_ast`: canonical JSON/MessagePack bytes of the AST, plus `ast_version`. Derived, not
  authoritative; can be rebuilt from `body_src` by a reparse job.
- `plain_text`: derived text for FTS, notifications, previews (Zulip stores `text_content`
  for push; Discord/Slack keep a plain `text` fallback).
- `mentions`: derived `user`/channel/role IDs, used for notifications and badges.

### Safe subset (closed set of node types)
Blocks: `doc`, `paragraph`, `heading` (levels 1-3), `bullet_list`, `ordered_list`
(depth <= 8), `list_item`, `code_block {lang?, text}`, `blockquote`, `table {align[], rows}`
(max 20 columns, 100 rows), `media {kind: image|video, file_id, alt, w, h}`, `attachment`
(server-generated card), `divider`. Inlines: `text`, `em`, `strong`, `strike`, `code`,
`link {href}`, `mention {kind: user|channel|role|broadcast, id}`, `media` (inline), `emoji`,
`br`, `spoiler` (optional).

Source syntax: GFM CommonMark with pipe tables, fenced code only (no indented code), ATX
headings, no reference links (`[text][ref]`/`[ref]: url`), no raw HTML, no `__`/`_` emphasis
(only `*`/`**`, following Zulip's accidental-formatting experience), `~~strike~~`.
Links: autolinks and `[text](url)` for `http`, `https`, `mailto` only. Internal references use
stable IDs encoded as allowed links: `[@Alice](hearth://user/123)`,
`[#general](hearth://channel/456)`, `[@mods](hearth://role/789)`; the parser turns these into
typed `mention` nodes. Store IDs, never display names: names change at any time, IDs do not.
Only explicit typed mentions notify; never scan raw text for `@everyone`, avoiding Slack's
documented accidental-parse footgun.
Media: `![alt](hearth://file/<id>)` only, never remote URLs in v1 (no hotlink tracking pixels
or IP leak). Server checks the file exists and the sender may reference it, sniffs MIME, and
emits `media{image|video}` with dimensions from the blob record; alt text is required.
All caps enforced in the parser and rejected on upload, not on render.

### Wire, versioning, clients, bots
- Clients receive `{ v: 1, blocks: [...] }`; unknown node `type` renders its `fallback` text
  child, so newer servers do not break old clients. Source is kept so old messages can be
  re-rendered when the parser improves (Zulip re-renders with `rendering_only` updates).
- Bots send `body_src` (markdown) or a restricted AST via the API, and receive both `src` and
  `ast`; markdown is the documented default for bot friendliness.
- Implement the parser as a pure port (`RichText`) wrapping `pkg/md`'s block/inline events
  and emitting our AST; renderers (native UI, future web HTML, test snapshots) consume only
  the AST. Because parsing is pure and local, an E2EE future can parse on the client and the
  server can store only ciphertext; notifications then need a client-supplied plaintext hint.
- Golden tests against CommonMark/GFM spec examples plus AST snapshots; parse must be total
  (never panic/loop on hostile input).

## Evidence

- CommonMark spec 0.31.2, and GFM is a strict superset adding tables, task lists,
  strikethrough, extended autolinks and the tagfilter HTML-filtering extension:
  https://spec.commonmark.org/current/ , https://github.github.com/gfm/
- Slack: rich text blocks are "preferred over `mrkdwn`", built from structured elements
  (section, list, quote, preformatted, user/channel/date/emoji/link nodes), and are what the
  composer produces: https://docs.slack.dev/reference/block-kit/blocks/rich-text-block
- Slack mrkdwn is a different syntax (`*bold*`, `_italic_`, `~strike~`, `<url|text>`,
  `<@U...>`, `<!date...>`) with no real list syntax, `&<>` control chars, and warnings that
  automatic parsing can turn untrusted text into an unintended `@everyone`:
  https://docs.slack.dev/messaging/formatting-message-text
- Discord uses markdown-like syntax: `**bold**`, `*italic*`, `__underline__`, `~~strike~~`,
  `||spoiler||`, `#`/`##`/`###`/`-#` headers/subtext, `[text](url)` with a URL confirmation
  prompt, `-` lists and `- -` nesting: https://discord.com/blog/make-your-discord-messages-bold-italic-underlined-and-more
- Matrix stores plain `body` plus `formatted_body` (`org.matrix.custom.html`); suggests an
  allowlist of ~38 HTML tags, per-tag attributes, `https/http/ftp/mailto/magnet` link schemes,
  `mxc://` image sources, and max 100 nesting depth:
  https://spec.matrix.org/latest/client-server-api/#mroommessage-msgtypes (the fetched copy of
  the instant-messaging module is at /tmp/opencode/hearth-r/23/matrix_im.md:43-95)
- Zulip runs two markdown implementations (authoritative Python backend + JS frontend with
  `contains_backend_only_syntax`), stores rendered HTML plus a `text_content` plain-text
  form, and documents accidental-formatting pain (only `*`/`**`, no `_`/`__`, no reference
  links, no `![]()` remote inline images): https://zulip.readthedocs.io/en/latest/subsystems/markdown.html
- Blood `pkg/md` already provides CommonMark/GFM parsing with pipe tables, task lists and
  strike, escapes raw HTML by default, checks link/image URL schemes, strips ANSI
  escapes/control/bidi controls, and exposes typed block/inline events for native renderers:
  /tmp/opencode/blood-src-0.0.25/pkg/md/README.md:20,33-36,57 ;
  /tmp/opencode/blood-src-0.0.25/pkg/md/block.blood:90-97 ;
  /tmp/opencode/blood-src-0.0.25/pkg/md/stream.blood:913
- ProseMirror-style systems keep schema JSON as the source of truth; markdown maps only to a
  CommonMark-style schema, so custom nodes need custom mapping (informal):
  https://discuss.prosemirror.net/t/document-representation-in-json/238

## Risks

- **Two representations drift.** `body_src` and `body_ast` can disagree after a bug or schema
  change. Mitigate: AST is always rebuildable, server rewrites both atomically on edit, and a
  versioned reparsing job exists. Never let clients edit the AST directly for user messages.
- **Markdown parsing is a DoS and correctness minefield** (nested emphasis, huge tables,
  pathological backticks). `pkg/md` claims linear table/code handling and has spec tests, but
  our caps and fuzz tests are still required; we did not benchmark or fuzz it here (UNVERIFIED).
- **Custom `hearth://` links leak into other renderers.** A copy-pasted message or plain
  Markdown viewer shows `[@Alice](hearth://user/123)` literally. Acceptable for v1.
- **E2EE breaks server-derived AST/plain_text/mentions.** Reserve client-side parsing and
  client-provided previews/notification hints now; do not assume the server can always parse.
- **Schema evolution**: later embeds, polls, math or diagrams need the unknown-node fallback
  and version field tested from day one.
- Slack's 3000-character mrkdwn limit and Discord's exact limits came only from search
  snippets (UNVERIFIED); our 16 KiB cap is a proposal, not benchmarked.
