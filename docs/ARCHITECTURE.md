# Architecture

Three programs share one set of packages:

- `hearthd`, the server. One program, one SQLite file, no other services.
- `hearth`, the desktop window (Linux, and an experimental Windows build).
- `hearth-cli`, the same client without a window: scripts, bots, tests and load.

## The one idea

Logic in the middle, the outside world at the edge. The packages that decide things (`chat`, `model`, `client`, `keyring`) never open a socket, write a file or read the clock by themselves. Time is passed in. Storage and randomness are Blood services: a function says `needs { store.Messages }`, and the program chooses the adapter once, in `provide { ... }`. If a function does not name a service, it cannot reach it, and the compiler checks that.

So tests run the real logic with memory storage and a fixed clock, and a new database or operating system is a new adapter, not a rewrite.

```
 hearth (window)   hearth-cli                    hearthd (server)
        \            /                                  |
         client, model, keyring              gate -> chat -> store
                |                                 relay     store_sql (SQLite)
               link  ---------- WebSocket ----------^
               call  ------------- UDP ------------- relay
                       wire: the messages both sides speak
```

## Packages

| Group | Package | Job |
|---|---|---|
| Shared | `wire` | Every request, answer and event, and their limits. Both sides depend on it; it depends on nothing |
| | `base` | IDs, permission rules, rate limits, network addresses |
| | `text` | Mentions in a message |
| Server | `gate` | Network edge: accepts connections, WebSocket, limits, slow readers. Knows nothing about chat |
| | `chat` | All server rules: accounts, communities, roles, messages, threads, unread, voice rooms, fleet |
| | `store` | The storage port: what the rules need from a database, as services |
| | `store_sql` | The storage adapter: SQL, migrations, SQLite |
| | `relay` | Authorized audio and video packets between callers in a room |
| | `ticket`, `config` | Signed fleet tickets; settings |
| Client | `link` | Network edge: connects, reconnects, limits what a server may queue |
| | `model` | What the client knows, and how each event changes it. Pure |
| | `client` | Sign in, resume, the queue of outgoing messages, edits and reactions (`outgoing.blood`), and the gate no plain text may pass in a private chat (`sealing.blood`) |
| | `rich`, `timeline`, `theme` | Markdown and code colours; scrolling long histories; colours and sizes |
| | `fetch`, `video` | Linked images and video, only after a click |
| Encryption | `vault` | The only package that calls Blood's crypto |
| | `seal` | Message and letter formats |
| | `keyring` | Keys on this device, which devices are trusted, who is in each chat |
| Voice | `voice` | Packets, video fragmentation and recovery, speech levels, jitter buffer and mixing. Pure |
| | `call`, `sound` | A running call, Opus, RNNoise, VP8 and MP3 decoding; microphone, speaker, screen and camera capture |

## A message, from key press to screen

1. **Window.** Enter becomes a `Msg`. `App.update` changes the state and returns an `Act`; `App.act` calls `Client.say`.
2. **Client.** In a community channel the text goes out as it is. In a private chat `keyring` encrypts it first. The request waits in the send queue, so nothing is lost while offline.
3. **Link.** The network thread for that server writes it to the WebSocket.
4. **Gate.** A connection thread checks size and rate and passes the text on.
5. **Chat.** One thread owns all chat state. It takes everything that is waiting as one batch, checks permissions and writes the whole batch to SQLite in one transaction. Only after that does it hand out answers and events. What someone sees is already on disk.
6. **Gate again.** The event is encoded once and the same bytes go to every reader. That is why 10,000 readers are cheap.
7. **Other clients.** `Client.receive` decrypts if needed, `model.apply` updates the state and names what changed, and only those parts are drawn again.

After a lost connection the client sends the number of the last event it saw and receives the ones it missed.

## Threads

Server:

| Thread | Work |
|---|---|
| Gate, plus up to 8 workers | Sockets |
| Chat (one) | All rules and the database. One owner means no locks and no races |
| Password | Argon2, which is slow on purpose |
| Relay | Voice, screen and camera sharing over UDP, never waits for chat |
| Fleet link | Connection to the hub, only on a node |

They only exchange messages. If the database fails, the chat thread stops the server instead of continuing with wrong state.

Window: one thread for drawing and state, one network thread per server, microphone and playback threads for a call, a video worker for capture and codecs, and workers for images. The microphone thread sends both audio and video so one owner advances the media encryption counter.

## The window

`Msg` in, state changes, `Act` out, then `draw` reads the state. Drawing changes nothing.

- `app.blood`: the state, `Msg` and `Act`. `server.blood`: everything that belongs to one server.
- `actions.blood`: what the person did. `events.blood`: what a server said.
- `navigation.blood`: which server and conversation is shown. Opening one loads it, sizes the panes and settles the keyboard.
- `frame.blood`, `sidebar.blood`, `messages.blood`, `composer.blood`, `dialog*.blood`: the parts on screen.
- `layout.blood`: which panes fit. `console.blood` draws the voice and member pane, and `console_scroll.blood` keeps its keyboard focus in view. `voice_panel.blood` draws the full voice room. Both views use the same call and playback meter.
- `message_parts.blood`: what a message row contains and how tall each part is, for heights, the height cache and drawing.
- `message_layout.blood`: shared rich-text layout for drawing, text selection hit testing and copied text.
- `device_notices.blood`: warnings about your own and your contacts' devices: how they combine, their limit, and removals. One per server, no I/O.
- `encryption.blood`: routes private-chat events and clicks to their server and draws safety numbers and device checks.
- `notice_strip.blood`: the one strip that shows device, group and mailbox notices, one at a time.
- `servers_*.blood`: the server list and entering a server through the hub.
- `main.blood`: the event loop and all adapters. `platform.blood`: what differs per operating system.

## Private chats

Every device has its own keys. A sending device distributes sender starts to eligible devices in encrypted letters, then encrypts each message once. After the first valid contact list, new contact devices need a trusted forward vouch or an explicit code check. For own-device history, the old and new devices each check the other's code locally. A full mailbox delays delivery to that device; retained starts can catch up while authorized clients are running. See `DECISIONS.md` for prerequisites and recovery limits.

This passed our tests, but the last independent review found serious problems. They were fixed; the fixes were not reviewed again. Treat it as experimental. Calls are encrypted only up to the server.

## Fleet

A hub is a normal server that also keeps a list of servers and signs 60-second tickets. Nodes dial out to it. Every channel lives on exactly one server, and the window connects to each server directly, so the hub carries no channel traffic. If the hub is down, everything except new entries and private chats continues. See `FLEET.md`.

## Where to add things

| Wish | Place |
|---|---|
| New request or event | `wire`, a rule in `chat`, a case in `model.apply` |
| Postgres | A second adapter beside `store_sql` for the services in `store` |
| File sharing | A storage service for files and a new part in `wire`; messages already have an attachments field |
| Bots and agents | They are accounts with their own token and limited rights, over the same protocol. `hearth-cli watch` prints one JSON object per line |
| Search | A new service in `store` for open channels; on the device for private chats, because the server cannot read them |
| Game streaming | `voice` packets already name their stream type, with values for video, game sound and input. `relay` forwards only audio today |
| Mac or Windows window | New adapters for paths, links, sound and wake-ups; the list is in `CLIENT.md` |

## Tests

Tests sit beside the code in `*_tests.blood`. Rules are tested against the real SQL adapter or memory storage, the network packages over real local sockets, and the window by drawing scenes without a screen. `tools/prove-*.sh` start the real programs: private chat with a second device, several servers with the hub going down, two windows at once, and a call through a bad network.
