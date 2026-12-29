# 53. Forward delivery

[Issue #33](https://github.com/prcastro/hearth/issues/33) · [Protocol](../PROTOCOL.md#messages)

## What should travel with a copy?

The destination needs a new message from the person sharing it. [Send](../../pkg/chat/messages.blood) already assigns an ID, author, timestamp and sequence, checks permissions, records the nonce and publishes to the channel. Reusing it also gives a forward its own deletion and retention behaviour. A message from a thread becomes a top-level post. Its original thread, quote, reactions and author stay in the source conversation.

A prefix in the body would break [standalone images](../../pkg/wire) and push a full-length message over the body limit. Keep the original text and a separate `forwarded` flag. [Mention processing](../../pkg/text/text.blood) requires claimed IDs as well as matching tokens, so sending no claims preserves the text without notifying those people again. Check the destination’s attachment permission for an image.

## Private destinations

The source ciphertext belongs to a particular chat and sender. The [sending client](../../pkg/client/sealing.blood) must have an opened body and seal a new [note](../../pkg/keyring/keyring.blood) for the destination. Put the label inside that note. The private chat server sees an ordinary encrypted send. The label conveys the sender’s intent; it cannot prove the original author or authenticate the contents against another conversation.

## Failure cases

Keep one nonce for each confirmation, including after a lost acknowledgement. Test both cursor replay and a fresh session snapshot. The queue must stop if the destination disappears or the account changes. A blocked device can delay delivery after the dialog has closed, so distinguish cancelling before confirmation from closing while delivery is pending.

See [server tests](../../pkg/chat/sharing_tests.blood), [client tests](../../pkg/client/client_tests.blood) and [storage tests](../../pkg/store_sql/messages_tests.blood).
