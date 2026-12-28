# Fleet: several servers, one account

A hub is a normal Hearth server with two extra jobs. There is no second protocol and no message forwarding.

1. **Directory.** It knows the servers of the fleet, their addresses and whether they are online.
2. **Tickets.** It signs short tickets that let its users enter the other servers without a new password.

Everything else follows from existing parts:

- Every community, channel and message lives on exactly one server. The client connects to each server it uses.
- Direct messages and groups between people of different servers live on the hub. They are sealed, so the hub cannot read them.
- A server dials out to the hub, over the normal `/gateway` WebSocket, and keeps that connection. The hub never dials a server.
- When the hub is down, people who already entered a server keep using it: their login there is an ordinary login. Only new tickets, the directory and direct messages stop.
- A hub that is broken into could sign tickets for anyone. That is the cost of one account everywhere. It cannot read sealed messages, and it holds no channel messages of other servers.

## Settings
- `mode = solo` (default): no fleet code runs.
- `mode = hub`: the server signs tickets. Its Ed25519 key is made at first start and stored in its database.
- `mode = node`: needs `hub_address`, `hub_token` and `public_address`. `public_address` is the `wss://` address clients use. `ws://` is accepted only for localhost and private addresses.
- `fleet_open` (node, default false): a person who enters for the first time joins every community of this server. When false they need an invite as usual.

## Frames
Requests:
- `AddServer { name }` → `ServerAdded { server, token }`. Hub admins only. The token is shown once and stored hashed.
- `RemoveServer { server }` → `Done`. Hub admins only. Ends the server's connection and its token.
- `Announce { token, address }` → `Fleet { server, node, key, blocked }`. Sent by a server instead of `Login`. `node` is its number for IDs (1 to 1023, never used twice), `key` the hub's public key, `blocked` the users whose account is disabled.
- `ListServers` → `Servers { servers }`.
- `GetTicket { server }` → `Ticket { ticket, address }`. `NotFound` for an unknown server, `Unavailable` when it has never announced itself.
- `Enter { ticket, device }` → `Session`, like `Login`. Sent to a server instead of `Login`.
- `BlockPerson { user, blocked }` → `Done`. Admins only: disables or enables the account, ends its connections and drops its logins; works in solo mode too.

Events: `ServerSet { server }`, `ServerRemoved { server }` to every hub user; `PersonBlocked { user, blocked }` to servers only.

`FleetServer { id, name, address, online }`.

## Rules
- A ticket names the server, the user (ID, name, display name), a random number and an end time 60 s ahead. The signature covers a fixed prefix `hearth ticket v1` and all of it. A server refuses a ticket for another server, a late one, a repeated one, and one signed by another key.
- A server pins the hub key at its first `Announce`. A different key later is refused and logged; the admin clears the pin on purpose.
- A person has the same ID on every server of the fleet. Entering again with a new ticket signs in a new device on the existing ticket account, keeps its local name and does not join its communities again. When the ID already belongs to an account with a password, the server refuses (`Conflict`). A disabled account is refused (`Forbidden`). When only the name is taken, it adds a number to the new name.
- An account made by a ticket has no password on that server: `Login` never works for it.
- A server keeps its own disabled accounts and the hub's blocked list apart: a person is shut out when either says so. The hub sends its disabled accounts as the `blocked` list; a node's own admin block stays local.
- A connection that announced itself is a server, not a person: it may send nothing but `Announce` and `Ping`, and receives only `PersonBlocked`.
- Blocking an account at the hub ends that person's connections and logins on every connected server, and on the others when they connect again.
- `Announce`, `Enter` and `GetTicket` are limited like `Login`.
- A server that loses the hub tries again with growing pauses (1 s to 60 s, with jitter) and never stops serving meanwhile.

## Later
- Servers behind a home router without an open port: the hub can carry the client connection through the server's own outgoing one.
- Company login (OIDC) belongs in the hub only.
