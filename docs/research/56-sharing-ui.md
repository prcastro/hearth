# 56. Sharing controls and inline previews

[Forward](https://github.com/prcastro/hearth/issues/33) · [Copy link](https://github.com/prcastro/hearth/issues/34) · [User guide](../../README.md#share-a-message)

## Two audience decisions

**Forward** gives the destination audience a permanent copy, including people who cannot read the original. The [picker](../../apps/hearth/dialog_forward.blood) shows the message, lets the sender search writable channels and existing chats on this server, then names the audience before confirmation. Choosing a destination alone cannot send a message. The source conversation, thread and drafts stay in place.

**Copy link** puts a reference on the clipboard. Only the reader with access to the original should see its context and excerpt. Show the same neutral card when access, connectivity or keys are missing. Never fetch media, expand another card inside the excerpt or forward preview text along with the link.

Keep the original’s device and order warnings visible in the forwarding dialog. An order warning on its own leaves the text readable in the preview. A device that still needs confirmation shows a warning in place of the excerpt.

## Layout and input

The [message menu](../../apps/hearth/message_row.blood) needs room above or below its trigger even on a one-message timeline pinned to the bottom. Keep the action order consistent for pointer and keyboard input, and return focus to the originating control.

Show one card for the first valid link in a draft or post. A link on its own can use the entire body area; an inline link needs space below the text. Record the layout during row construction and use it in both [measurement](../../apps/hearth/message_text.blood) and drawing. A fixed card height keeps the scroll position stable while a reply arrives or access changes.

See [dialog scenes](../../apps/hearth/dialog_forward_tests.blood), [menu scenes](../../apps/hearth/messages_tests.blood) and [preview scenes](../../apps/hearth/message_preview_tests.blood).
