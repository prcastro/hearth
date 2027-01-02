# Fleet: several servers, one account

A hub is a normal Hearth server with two extra jobs. All servers use the same protocol.

1. **Directory.** It knows the servers of the fleet, their addresses and whether they are online.
2. **Tickets.** It signs short tickets that let its users enter the other servers without a new password.

Everything else follows from existing parts:

- Every community, channel and message lives on exactly one server. The client connects to each server it uses.
- Message links can cross servers in the same fleet. The desktop matches the hub fingerprint and directory ID from [the signed-in session](PROTOCOL.md#messages) and requires the same hub account on both connections. It asks the source server directly over the reader’s own connection. A local password login on a node can preview links within that node only. An unavailable source, missing access or unavailable decryption key leaves the message hidden.
- Direct messages and groups between people of different servers live on the hub. They are sealed, so the hub cannot read them.
- A server dials out to the hub, over the normal `/gateway` WebSocket, and keeps that connection. The hub never dials a server.
- When the hub is down, people who already entered a server keep using it: their login there is an ordinary login. Only new tickets, the directory and direct messages stop.
- A hub that is broken into could sign tickets for anyone. That is the cost of one account everywhere. It cannot read sealed messages, and it holds no channel messages of other servers.

## Settings
- `mode = solo` (default): no fleet code runs.
- `mode = hub`: the server signs tickets. Its Ed25519 key is made at first start and stored in its database.
- `mode = node`: needs `hub_address`, `hub_token` and `public_address`. `public_address` is the `wss://` address clients use. `ws://` is accepted only for localhost and private addresses.
- `fleet_open` (node, default false): a person who enters for the first time joins every community this server, stopping at the 100-community limit. When false they need an invite as usual.

## Frames
Requests:
- `AddServer { name }` → `ServerAdded { server, token }`. Hub admins only. The token is shown once and stored hashed.
- `RemoveServer { server }` → `Done`. Hub admins only. Ends the server's connection and its token.
- `Announce { token, address, challenge }` → `Fleet { server, node, key, blocked, proof }`. Sent by a server instead of `Login`. `node` is a random free number for IDs (1 to 1023), `key` the hub's public key, `blocked` the users whose account is disabled, and `proof` the hub's signature over the node's fresh `challenge` with its hub key.
- `ListServers` → `Servers { servers }`.
- `GetTicket { server }` → `Ticket { ticket, address }`. `NotFound` for an unknown server, `Unavailable` when it has never announced itself, `Forbidden` for a bot.
- `Enter { ticket, device }` → `Session`, like `Login`. Sent to a server instead of `Login`.
- `BlockPerson { user, blocked }` → `Done`. Admins only: disables or enables the account, ends its connections and drops its logins; blocking also cancels the person's open invites. Works in solo mode too.

Events: `ServerSet { server }`, `ServerRemoved { server }` to every hub user; `PersonBlocked { user, blocked }` to servers only.

`FleetServer { id, name, address, online }`.

## Rules
- A ticket names the server, the user (ID, name, display name), the server's signed address, a random number and an end time 60 s ahead. The signature covers a fixed prefix `hearth ticket v2` and all of it. A server refuses a ticket for another server, one whose address differs from its `public_address`, a late one, a repeated one, and one signed by another key. A clock difference of up to 5 s either way is accepted; further apart is refused with a clear error.
- A server pins the hub key at its first `Announce` and verifies the hub's proof over its fresh challenge before trusting the key or applying the blocked list. A different key, a bad proof or a block event before a successful announce is refused; the admin clears the pin on purpose.
- A stolen node token can still announce as that node, change the address shown in the hub directory, receive hub block lists and `PersonBlocked` events, and replace the node's connection. It cannot sign tickets; tickets name the address the hub holds, so the real node refuses tickets made for an attacker's address.
- A person has the same ID on every server of the fleet. Entering again with a new ticket signs in a new device on the existing ticket account, keeps its local name and does not join its communities again. When the ID already belongs to a local password account, the server refuses (`Conflict`); a bot is refused (`Forbidden`). A disabled account is refused (`Forbidden`). When only the name is taken, it adds a number to the new name.
- Only accounts made by a ticket can be entered or blocked by the hub. An account made by a ticket has no password on that server: `Login` never works for it. The node's own password accounts and bots are never affected by hub tickets or hub blocks.
- A server keeps its own disabled accounts and the hub's blocked list apart: a ticket account is shut out when either says so; a local password account or bot only by the local block. The hub sends its disabled accounts as the `blocked` list; a node's own admin block stays local. Solo mode ignores the hub list, and forgetting the hub clears it.
- A connection that announced itself is a server, not a person: it may send nothing but `Announce` and `Ping`, and receives only `PersonBlocked`.
- Blocking an account at the hub ends that person's connections and logins, and cancels their open invites, on every connected server. The others do the same when they connect again, if the person is still blocked then.
- Used tickets are kept for a day after their end time, so a clock that steps back by less than that cannot make one valid again.
- `Announce`, `Enter`, `GetTicket` and per-person entries are limited like `Login`.
- A server that loses the hub tries again with growing pauses (1 s to 60 s, with jitter) and never stops serving meanwhile.
- Node numbers are chosen at random from the free numbers when a server first announces and kept thereafter, so a restored hub backup does not hand out the next sequential number to a new server.

## Later
- Servers behind a home router without an open port: the hub can carry the client connection through the server's own outgoing one.
- Company login (OIDC) belongs in the hub only.
