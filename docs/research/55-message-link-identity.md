# 55. Message identity across servers

[Issue #34](https://github.com/prcastro/hearth/issues/34) · [Fleet](../FLEET.md)

## Which server owns a link?

Message IDs can overlap across servers. Names can change and two members can use different addresses for the same fleet server. The hub’s public key and each node’s directory ID already identify the fleet and server. The [session](../../pkg/chat/session.blood) supplies a fingerprint of that key and the directory ID, using zero for the hub. A standalone server has no directory, so its links depend on the exact configured gateway address. Changing that address can make old standalone links unavailable.

The [desktop resolver](../../apps/hearth/message_link.blood) matches the origin and server against existing signed-in sessions, checks local visibility and asks the source server. Both sessions must belong to the same hub account, including when the answer is already cached. A node’s local password account can have the same numeric ID as an unrelated hub account. The session’s `hub_account` flag keeps those accounts separate. The resolver never opens an address, enters a fleet server or exchanges a login ticket on the strength of pasted text. The link contains no author or body. Its numeric IDs and origin fingerprint are visible to anyone who gets the link.

## Keeping the preview current

The [preview cache](../../pkg/model/preview.blood) belongs to the source session. It holds at most 128 results, including misses. Matching outstanding requests are shared. A source edit updates the card; a deletion hides it. Permission changes retire affected lookups as well as completed entries, so a late reply cannot restore a revoked preview. Disconnecting clears the cache.

For a temporary lookup failure, retry once while the link is visible. Wait at least two seconds and respect any longer delay requested by the server. After another temporary failure, a source edit can prompt a new lookup once that delay expires.

The [client](../../pkg/client/opening.blood) opens private previews through its existing keyring. The preview has its own open state so evicting it cannot change history, pagination or the read position. Test equal IDs in different fleets, unavailable sources, late replies and sealed content in the [desktop](../../apps/hearth/message_link_tests.blood), [model](../../pkg/model/preview_tests.blood) and [client](../../pkg/client/preview_tests.blood).
