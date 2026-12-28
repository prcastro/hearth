# 54. Looking up the message behind a link

[Issue #34](https://github.com/prcastro/hearth/issues/34) · [Protocol](../PROTOCOL.md#messages)

## Why an exact lookup?

[History](../../pkg/chat/messages.blood) pages by sequence. A page can omit an old message, include neighbouring messages and change the client’s pagination state. The [storage interface](../../pkg/store/store.blood) already provides `Messages.get(channel, message)`, backed by a channel-scoped [SQLite index](../../pkg/store_sql/schema.blood). An exact request can reuse it without a global ID search or a new index.

## Access checks

1. The viewer sends `GetMessage` to the source server with the channel, thread and message IDs from the link.
2. The server calls [visible_channel](../../pkg/chat/live.blood) before reading the message. This covers membership, channel overwrites, private chats and bot scopes. A link supplies no additional authority.
3. The server checks the returned message against the channel and thread. Missing, deleted, inaccessible and mismatched targets all produce `NotFound`.
4. Only the requester receives `MessageFound`. Reading a preview requires no history, follow or read-mark operation. Private message contents remain encrypted.

[Server tests](../../pkg/chat/sharing_tests.blood) exercise the same target from different accounts, wrong threads, private conversations, restricted bots, deleted messages and rate limits.
