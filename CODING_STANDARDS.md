# Hearth coding standards

Before editing, trace a similar change from its entry point to a test that observes the result. Use [Architecture](docs/ARCHITECTURE.md) to find the package that owns the behaviour and [Decisions](docs/DECISIONS.md) to check the constraints behind it.

## Desktop components

### Put state with its owner

The window uses one message loop. [App](apps/hearth/app.blood) owns the window, theme, active call and list of servers. Each [Server](apps/hearth/server.blood) owns its client, sidebar, overlay and two independent instances of the same `Room`:

```text
Server
├── main: Room    → Messages + Composer    (Side.Main)
├── side: Room    → Messages + Composer    (Side.Thread)
└── overlay       → one of Dialog, Switcher, Safety, … or None
```

Implement conversation behaviour once. Pass `Side` to select the pane and `model.ThreadKey` to identify the conversation. Carry `ServerKey` across asynchronous work: the user can switch servers before a reply arrives.

### Follow `Msg → App.update → Act`

1. [draw](apps/hearth/frame.blood) reads state and binds clicks and keys to `Msg` values. Keep I/O and state transitions out of drawing.
2. [App.update](apps/hearth/actions.blood) routes the message to the owning pane. Its `on` handler updates local state and returns `Vec<Act>` for work outside the pane.
3. `App.act` coordinates panes and calls the client. Queue desktop work such as clipboard access as an `Errand` for [main.blood](apps/hearth/main.blood).

Incoming frames follow a separate path through [events.blood](apps/hearth/events.blood). Resolve the server by key and use `model.Change` to refresh the affected panes.

To show a channel, thread, community or server, call `App.open` in [navigation.blood](apps/hearth/navigation.blood). Say why: `.Choose` when the person picked this conversation, `.Browse` when they are looking around in the sidebar, `.Answer` when the server replied to an earlier request (it moves the keyboard to the new conversation only if the message box on screen has it while empty and not composing, or if the answer completes the dialog that asked for it; otherwise the keyboard stays where it is, or nowhere if that message box is gone) and `.Background` when nobody asked. Only `navigation.blood` sets `here` and `thread`. Three other places set `shown`: loading saved servers at startup, keeping the index right when a server is removed, and the short swap in `events.blood` around device checks. To put the keyboard in a message box, call `App.type_in`. Do not remember which box had it; `App.return_focus` works that out from what is on screen.

### Reuse the control that owns the interaction

Keep colours, type sizes and spacing in [pkg/theme](pkg/theme/theme.blood), independent of `ui`. [look.blood](apps/hearth/look.blood) turns those values into styles. Use semantic colours such as `selection`, `error` and `on_accent` so both Soot and Paper work.

Keep one-off layouts in the feature. When two panes need the same interaction, share it in `apps/hearth/ui_*.blood`. Pass a stable key, the current value and the message to emit. The feature decides what happens; the control handles layout, focus and accessibility. When only the contents vary, pass a drawing closure as `permission_row` does.

| Interaction | Use |
| --- | --- |
| Run an action or switch a setting on and off | [action_button, toggle_button](apps/hearth/ui_button.blood). Use `control_button` for a custom style. Plain and emoji labels share sizing and focus handling. |
| Choose one of several values | [segment](apps/hearth/ui_choice.blood). Send the chosen value on every activation. |
| Select a list item | [selectable_row](apps/hearth/ui_row.blood). Supply the label, detail and selected state. Keep keyboard focus distinct from selection. |
| Show a person or mentions | [identity_avatar, mention_badge](apps/hearth/ui_identity.blood). Use `direct_color_id` for direct chats. The badge announces the full count even when it displays `99+`. |
| Edit a single line | [text_field](apps/hearth/ui_field.blood). Keep password masking in [secret_field](apps/hearth/secret_field.blood) and multiline editing in the [composer](apps/hearth/composer.blood). |
| Scroll a form with controls | [scroll_area](apps/hearth/ui_scroll.blood). The toolkit's Tab skips controls scrolled out of view, so bind a `TabStop` to each one as [Voice settings](apps/hearth/dialog_voice.blood) does. |
| Open an overlay | [modal](apps/hearth/ui_modal.blood) provides the backdrop, viewport bounds, dialog semantics and Escape binding. |
| Edit permissions | [permission_row](apps/hearth/ui_permissions.blood) renders the shared [permission descriptions](apps/hearth/permissions.blood). Roles supply a switch; channel access supplies Inherit, Allow and Deny. |

**Example: New channel.** In [dialog_channel.blood](apps/hearth/dialog_channel.blood), **Private** emits `.Dialog(.ChannelPrivate(true))`. `Dialog.on` assigns that value to `dialog.channel.private`. On confirmation, `channel_confirm` validates the form and returns a `CreateChannel` request via `Act.Ask`. Selecting **Private** twice must still submit `private: true`. The [scene test](apps/hearth/gui_regression_tests.blood) checks both the radio state and the outgoing request.

**Example: Ctrl+K.** The [switcher](apps/hearth/switcher.blood) keeps focus in the query field while the arrow keys move the selection. Both single-server and multi-server searches use `Switcher.navigate`. The highlight, accessible selection and Enter action must agree on the same result.

Lists that move a chosen row while rows change use [list_choice.blood](apps/hearth/list_choice.blood). Callers build one `ListRows` value with the identities and the current default, and say whether the default stays held or follows live; the module owns movement, wrapping, grid columns, a vanished row and the visible rows.

### Add a form

- Add a `DialogKind` and the needed `DialogMsg` cases in [dialog.blood](apps/hearth/dialog.blood). Group feature fields in a form such as `ChannelForm` in `dialog_<feature>.blood`. Reuse the dialog’s busy state, inline problem, request tracking and footer.
- Route Enter and the primary button through the same confirmation handler. Disable the control and guard the handler while busy. Match replies by request number before closing or showing an error.
- Set `Dialog.focus_id` to a real control under `modal_panel_id("dialog")`. For a separate overlay, set `Overlay.focus_id`. Keep Tab inside the panel and let `App.update` restore focus on dismissal.
- Keep actions visible at 720×480. Give long content a bounded scrolling body as in [Voice settings](apps/hearth/dialog_voice.blood). Wrap or truncate long labels. Use plain words and sentence case.

### Change a message row

Keep drawing proportional to the visible rows plus overscan. Use [pkg/timeline](pkg/timeline) for scroll position and reuse parsed text by message version. Preserve the reader’s position when older messages arrive and keep readers at the end pinned there.

[message_parts.blood](apps/hearth/message_parts.blood) describes what a row contains. The estimated height, measured height, cache identity, text position and drawing all follow from it. To add or change a part:

1. Add the fact to `RowParts` and set it in `row_parts`. If it comes from the message, record it in `row_content`. If it can change without the message changing, such as device trust or a failed send, set it in `live_parts` in [messages.blood](apps/hearth/messages.blood).
2. Add the part to `RowPart` and `ROW_PARTS`, in drawing order, and give its height in `RowParts.fixed_height`.
3. Draw it in `draw_part` in [message_row.blood](apps/hearth/message_row.blood), using the height it is given.
4. Add the row to `pt_cases` in [message_parts_tests.blood](apps/hearth/message_parts_tests.blood). That test compares the counted height with the drawn one.

A part whose height depends on wrapped text shares its wrapping between counting and drawing, as [message_warnings.blood](apps/hearth/message_warnings.blood) does. `describe_row` in [messages.blood](apps/hearth/messages.blood) is the only place that builds a row. `Messages.sync` calls it to store rows and drawing calls it again with the current message, so a stale row cannot show deleted or locked content. Do not keep message text, link targets or quoted text in a row; read them from the model when drawing. A deleted or locked message hides its text and link card but keeps its quote, reactions and reply bar when the model still has them. After any change, call `Messages.sync`: it compares every row with the model, so callers never say what changed. `Messages.prepare_window` parses every row that could be drawn, using the least height each row can have. A row's `least_height` must never exceed its drawn height. Measure a row from the document it draws; never store an estimate as a measured height.

`message_version` identifies the text for the parse cache; `layout_id` identifies the row's height, including the stable message identity and every part. Keep them separate. Scrolling and refreshing must retain the measured height while `layout_id` is unchanged.

## Package boundaries

- **Effects.** Pass time into the rules. Declare storage and randomness with `needs`; select adapters with `provide` at the edge. Define storage operations in [pkg/store](pkg/store) and keep SQLite and migrations in [pkg/store_sql](pkg/store_sql).
- **Clients.** Keep event application pure in [pkg/model](pkg/model/apply.blood). Route sends, edits and reactions from both desktop and CLI through [pkg/client](pkg/client). Keep device trust in `pkg/keyring` and cryptographic primitives behind `pkg/vault`. A private chat must never fall back to sending plaintext.
- **Server.** Enforce [access rules](pkg/base/access.blood) in `pkg/chat` even when the UI hides the action. Use [visible_channel](pkg/chat/live.blood) so hidden and missing channels give the same answer. Validate, write, update memory, then queue events. Use `publish` for replayable events and `show` for live updates. [The chat thread](apps/hearthd/chat_thread.blood) releases the outbox only after the batch commits.
- **Protocol.** Keep requests, replies, events and limits in [pkg/wire](pkg/wire). `wire.Id` uses decimal strings in JSON; `wire.NONE` is zero. For a protocol change, update [the specification](docs/PROTOCOL.md), [wire examples](pkg/wire/wire_tests.blood) and both ends together.

## Blood conventions

- Use `pub` for exports and `priv` for helpers. Prefer named variants to several positional booleans. Borrow with `get_view` when reading; clone when the new owner needs a copy.
- Express intent through names and small functions. [tools/check.sh](tools/check.sh) rejects ordinary line and block comments. For an unavoidable dependency workaround, use a brief `///` note linking to the upstream constraint.
- Bound external sizes and counts before allocation, arithmetic, indexing or slicing. Return typed errors on malformed input. Use `std.SecureMap` for keys an attacker controls. Keep passwords, tokens and message bodies out of logs.
- Reuse buffers in audio and packet loops. Use `viewers_of` to avoid scanning the entire community for each message. Measure hot-path changes in a [release build](docs/PERFORMANCE.md).

## Verify the change

Put tests beside the code in `*_tests.blood`. Name each test with a sentence describing the expected behaviour. For a regression, first observe the test fail for the expected reason. Exercise the public API, limits and malformed input. Use `verify.property` for invariants.

- **Desktop:** Drive new window tests through [WindowWorld](apps/hearth/window_world_tests.blood), the way server tests use [World.ask](pkg/chat/world_tests.blood). It starts signed in, sends real frames, opens conversations through `App.open`, clicks and presses keys through `ui.Scene`, and draws the real window, so a new overlay needs no test change. It never sets `here`, `thread`, `shown` or a client field. Wrap a test body in `provide { client.Store.Memory, std.sys.Random.Fixed, Measure.Fixed } { ... }` so the world has its three providers. Check the emitted action or request, visible focus, accessible label and state, and bounds at 720×480. Check shared styles in both themes. For layout changes, inspect a screenshot using a [demo scene](apps/hearth/demo.blood). An older file moves to the world when you next change it.
- **Server:** Use [World.ask](pkg/chat/world_tests.blood) to check the requester’s answer, events for authorised peers, silence for excluded peers and durable state after reload.

Use the [README setup](README.md#try-it) from the repository root. Run `blood check`, `blood lint` and `blood test` for the affected code. For example:

```sh
blood check
blood lint apps/hearth pkg/theme
blood test apps/hearth pkg/theme
mkdir -p bin
blood build hearth_demo.main --dev -o bin/hearth-demo
HEARTH_DEMO=voice-settings tools/shot.sh bin/hearth-demo bin/voice.png search --name Hearth windowsize 720 480
```

Run `tools/check.sh` for the full CI check. Report what passed, what failed and anything left unverified.
