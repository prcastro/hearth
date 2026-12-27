# 27 — Desktop chat UX: layout, unread, keyboard, density, own look

## Recommendation

Build a calm, keyboard-first three-pane client, not a Discord skin. Default window 1280×800, minimum 720×480.

**Layout (design tokens, not yet verified in a running UI)**
- Workspace/server rail: 64px; channel sidebar: 244px default, resizable 200–320px, collapsible. Right thread/profile pane: 300px, closable; below 1000px hide it automatically, below 760px overlay the sidebar.
- Channel header: 48px. Message timeline: flexible, content column capped at 920px like Zulip's 918.6px cap. Composer: bottom, min-height 44px, grows to 40% of window height; attachments and send controls stay pinned.
- Avatar 36px, gutter 48px, message horizontal padding 20px. Group gap 12px; same-author gap 2px. Metadata 12px, body 16px, channel title 14px semibold.
- Threads and replies open in the right pane (Discord's split-view pattern), never a modal.

**Density**
- Two modes: Comfortable (16px body, line-height 1.45, avatar + name on first message) and Compact (14px body, line-height 1.3, no avatar gutter, timestamp inline before name). Make UI density separate from text size and app zoom, as Discord does.
- Sidebar rows 32px comfortable / 28px compact; 24px minimum hit target, 32px preferred; icon buttons 32×32 with 18px glyphs.

**Message grouping**
- Start a new group on: author change, day boundary, system event, reply/thread change, or >5 minutes since the previous message in the group. Continuation rows align to message text and show a hover timestamp. Five minutes is a product choice, matching MUI's default grouping window; neither Slack nor Discord publishes a confirmed rule (UNVERIFIED).
- Show date separators at local midnight and a "New messages" divider persisted per channel cursor.

**Unread**
- Separate four states, using shape + weight, never colour alone: (1) mention/DM: filled badge with count in accent-red; (2) ordinary unread: small accent dot + bold channel name; (3) muted: no dot; (4) active channel: raised background only. This avoids Discord's long-running complaint that one red dot conflates mentions and ordinary activity.
- Inbox/All-unreads view lists conversations by newest unread, with a jump to first unread. Marking a channel read clears its badge only after the timeline is actually viewed; Alt+Click a message marks unread.

**Keyboard model (Slack's complete set + Discord conventions)**
- Ctrl/Cmd+K: quick switcher (channels, DMs, people, commands). Empty query shows recent; fuzzy match; Up/Down + Enter.
- Alt+Up/Down: previous/next channel. Alt+Shift+Up/Down: previous/next unread. Ctrl+J: newest unread in channel. Esc: mark channel read; Shift+Esc: mark all read. Ctrl+Shift+A: all unreads. Up from empty composer edits last message. F6/Shift+F6 cycles regions. Ctrl+/ opens shortcut cheatsheet; Ctrl+, settings.
- Do not invent single-letter global shortcuts that fight text input; v1 keeps bindings remappable.

**Own look — "Hearth" warm ember palette (contrast checked with WCAG formula)**
- Typography: one bundled UI sans with tabular numerals (e.g. IBM Plex Sans, OFL, same family Zed bundles) and one mono for code (JetBrains Mono, OFL); max two families, sizes 12/14/16/20, weights 400/600. If bundling is too costly, ship a system-ui stack and test metrics on Linux (UNVERIFIED).
- Dark: canvas `#16181A`, panel `#101214`, raised `#202326`, border `#2C3034`, text `#ECEAE4` (14.8:1), muted `#A7A49C` (7.2:1), faint `#85827A` (4.6:1), ember accent `#FF9A62` (8.5:1), link `#7FC8E8` (9.6:1), mention badge `#B8322A` with white text (6.0:1).
- Light: canvas `#FAF8F4`, panel `#F1EEE8`, raised `#FFFFFF`, border `#D9D4CA`, text `#1E1D1B` (15.9:1), muted `#5D5A54` (6.5:1), faint `#6F6B64` (5.0:1), ember accent `#AD4219` (5.6:1), link `#0B6E8A` (5.5:1), badge as dark.
- Shape: 6px radius controls/rows, 10px cards, 1px borders, no giant pills or guild-wall; avatars are rounded squares (8px), status is a small ring. Focus ring: 2px ember with 2px offset, at least 3:1 against adjacent surfaces.
- Generate themes in OKLCH/LCH from three inputs (base, accent, contrast) so a high-contrast theme is a slider, not 100 hand-written colours — Linear's approach.

**Quick switcher and search**
- One modal invoked from anywhere; group results (Channels, DMs, People, Commands), show server/channel breadcrumb, show unread count on rows, no nested menus. Search in current conversation is Ctrl+F; global search owns Ctrl+Shift+F and opens a results pane.

## Evidence

- Discord official display settings: UI Density Compact/Default/Spacious; Compact chat mode hides avatars, reduces spacing, puts message on same line as name; "Space Between Message Groups" slider only separates different users; chat text size is separate from zoom; Ctrl/Cmd +/- zooms; role colours can be shown as a dot; split view for threads. https://discord.com/blog/making-discord-on-desktop-look-just-right-display-settings-to-ease-the-eyes
- Discord shortcut guide (official): Ctrl/Cmd+K quick switcher, Alt+Up/Down channels, Ctrl+Alt+Up/Down servers, Alt+Shift+Up/Down unread channels, Shift+PageUp oldest unread. Some unread bindings conflict across docs; verify in-app. https://support.discord.com/hc/en-us/articles/31232432266647-Discord-Commands-Shortcuts-and-Navigation-Guide
- Discord sidebar numbers are community observations, not official: pinned/collapsed server rail 72px, expanded ~220px; channel sidebar hover 240px. Treat as UNVERIFIED against current builds. https://github.com/PINPAL/CompactDiscordServers , https://github.com/maenDisease/Float
- Discord unread-badge complaints: users report white dot = ordinary unread vs red = mention, and ask for colour/shape separation; forum posts are self-selected feedback, not research. https://support.discord.com/hc/en-us/community/posts/360030933231-System-Tray-notification-badge-differentiate-mention-vs-unread-messages
- Slack official shortcuts: Ctrl/Cmd+K jump to conversation, Ctrl/Cmd+F search in conversation, Alt+Up/Down channels, Alt+Shift+Up/Down unreads, Ctrl+J newest unread, Esc mark read, Shift+Esc all read, Alt+Click mark unread, Ctrl+Shift+A all unreads, F6/Shift+F6 move sections, arrows resize left sidebar after F6, Ctrl+B/I/code/block formatting, Up edits last message from composer. https://slack.com/help/articles/201374536-Slack-keyboard-shortcuts-and-commands
- Slack 2020 redesign: navigation bar with search/recent conversations, mentions/reactions/files/people/apps at top of sidebar, compose button, collapsible custom sections; Slack's research found a bottom-of-sidebar compose button was ignored, so it moved to the top (per Stanford IT summary). https://slack.com/blog/productivity/simpler-more-organized-slack , https://uit.stanford.edu/news/new-look-and-feel-stanford-slack
- Slack/Telegram exact pixel specs are not published; our Slack values are design targets (UNVERIFIED). Telegram Desktop adds compact single-column mode when the window is narrowed; bubble max width is said to match Telegram Desktop but no official number was found. https://telegram.org/blog/desktop-compact , https://gitlab.com/ubports/development/apps/teleports/-/merge_requests/348
- Zulip open-source CSS (`web/styles/app_variables.css`, main branch): base font 14px, legacy line-height 20/14, left sidebar min(viewport/3, 289px), right sidebar min(20vw, 288px), message area max 918.6px, avatar 35px in 46px column, message vertical margin 7px, preview embed height 112px, compose formatting row 28px. User font size 12–20px and line spacing are settings. https://github.com/zulip/zulip/blob/main/web/styles/app_variables.css , https://zulip.com/help/font-size , https://zulip.com/help/line-spacing
- Zed defaults (`visual-customization` docs): UI font 16, buffer 15, line height comfortable 1.618 / standard 1.3, project panel 240px, outline 300px, collaboration 240px, agent panel 640px flexible with left/right/bottom dock, tab close button hover-only, live theme preview and separate light/dark/system themes. https://zed.dev/docs/visual-customization.html , https://zed.dev/docs/appearance.html
- Linear UI redesign: themes generated from base colour, accent colour, and a contrast variable (30–100) using LCH; reduced chrome colour so neutrals stay neutral; navigation sidebars made dimmer than content; Inter Display for headings, Inter for text; denser navigation alignment. https://linear.app/now/how-we-redesigned-the-linear-ui
- WCAG 2.2: text ≥4.5:1 (≥3:1 for large text ≥24px, or ≥18.5px bold); non-text UI components/graphics ≥3:1; pointer targets ≥24×24 CSS px minimum (AA) with 44×44 enhanced; focus must stay visible and not rely on colour alone. https://www.w3.org/WAI/WCAG22/Understanding/contrast-minimum.html , https://www.w3.org/WAI/WCAG22/Understanding/target-size-minimum.html
- Message grouping: MUI's chat timeline defaults to grouping consecutive same-author messages and offers a time-window key defaulting to 5 minutes; no official Slack/Discord rule was found. https://mui.com/x/react-chat/headless/examples/grouped-message-timeline/

## Risks

- Density × text size × zoom creates many layout states; fixed px tokens can clip translated labels (German), CJK line heights, and 150% scaling. Test at 100/125/150% and 720px width before locking tokens.
- Bundling fonts fights "small binary"; system-font fallback changes metrics and wrapping. Measure font bytes and make line layout tolerate metrics changes (UNVERIFIED).
- Custom palette can silently fail contrast in new themes; enforce token-pair tests in CI and require shape/weight cues for unread and presence.
- Keyboard-first conflicts with desktop shortcuts and IME composition; make bindings remappable and never steal keys while composing.
- Grouping, unread dividers and bottom anchoring interact with virtualized timelines; reserve heights and handle edits/deletes/jump-to-unread in topic 28's algorithm.
