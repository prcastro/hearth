# Design in detail

How each part behaves. The reasons are in `DECISIONS.md`, the code layout in `ARCHITECTURE.md`.

## Threads

**Reply with quote** (quotation marks) quotes a message in the current conversation or thread. **Reply in thread** (arrow) opens the thread.

Any top-level message in a channel, group or direct message can start a thread. Replies do not appear in the main timeline; the root message shows reply count, recent participants, last reply time and an unread mark. Selecting it opens the thread in a side pane beside the conversation, or replaces the timeline on narrow windows.

Threads are one level deep and inherit the channel's permissions. A reply can quote another message, and `reply_in_threads` is a separate permission from `send_messages`. Every message has a `thread_id` (`0` for top level, otherwise the root message ID) and replies use the channel's own sequence. The root stores `reply_count` and `last_reply_seq`. Read state is per user and channel for the main timeline and per user and thread for followed threads. Following happens by starting or replying to a thread, being mentioned in it, or choosing Follow; a mention always notifies. The Threads view lists followed threads, unread first. Deleting a root with replies leaves a tombstone.

## Server and storage

One binary runs in `solo` (default), `node` or `hub` mode. Nodes dial out, each channel has exactly one owning server, and local use continues when the hub is down.

SQLite is used through `bsqlite` behind a storage port: one writer, WAL, `synchronous=FULL`, group commit, persist before broadcast. A Postgres adapter is planned for later. There is a durable event log with client cursors for resume, trimmed with `resync_required`; replay re-checks permissions.

IDs are 64-bit snowflakes plus a per-channel `seq`, written as strings in JSON. Messages are encoded as JSON with `std.Json`, pinned by golden files, encoded once per event and sent as the same bytes to every recipient. The server never fetches URLs posted by users.

One SQLite database is used per deployed server, with a separate small one for the hub. Channels, roles and members carry their community ID; messages carry only their channel ID. The `sql.sqlite` adapter is used. Messages are clustered `WITHOUT ROWID` with primary key `(channel_id, thread_id, seq)`, and hot paging reads through that primary key rather than a secondary index; a test guards this.

## Permissions and accounts

Roles hold permission bitmasks, with per-channel overwrites. Within a role layer, deny beats allow. The owner and administrators bypass permission checks; a timeout masks permissions last. Nobody can grant a permission they lack, or edit a role ranked at or above their own top role.

Passwords use Argon2id. Device logins use a hashed opaque token, one per device. Sign-up is invite-only, with a single-use first-admin token. Bots are accounts with `kind = bot` and scoped tokens.

## Text, media and voice

Markdown (GFM) source is the stored form. The client renders it with `pkg/md`; the server only scans for mentions, and shared test cases keep both in agreement. Raw HTML is shown as text. Only `http` and `https` links open. Linked images and video load on click in a fixed-size box; video uses the system `ffmpeg` as a subprocess and falls back to a link. Attachments are in the protocol from v1, but upload comes later.

Choosing an image uses the system file dialog: the `org.freedesktop.portal.FileChooser` portal on Linux, through libdbus loaded at run time, and `IFileOpenDialog` on Windows. It belongs to the Hearth window and runs on its own thread, so the app keeps running. If Linux cannot show the dialog, because the portal is missing, has no file chooser or does not answer within 10 seconds, Hearth opens its own file browser. Leaving the conversation closes the dialog and leaves a note there; drafts never change. Any feature can open the dialog through the `FilePicker` service. `tools/test-picker-linux.sh` tests the Linux side against a fake portal.

Color emoji in messages, quotes, code, reactions and the reaction picker are drawn as Twemoji 72×72 PNG images packed into the `hearth` binary. Each window keeps at most 128 emoji images in a least-recently-used cache, never evicting one the current frame has drawn, and falls back to the monochrome font when the cache or the window's 256 image slots are full. Twemoji artwork is by Twitter and contributors, licensed under CC BY 4.0, with the licence in `assets/emoji/LICENSE-GRAPHICS.txt` and provenance in `assets/emoji/README.md`; the Profile screen names the credit. The embedded Noto Emoji font still draws fallback emoji, the composer draft, the sidebar, channel names and notices; no font file is installed. Linux loads the font from memory; Windows keeps a checked copy in `%LOCALAPPDATA%\Hearth`. Noto Emoji is licensed under the SIL Open Font License 1.1, with the licence text in `assets/fonts/NotoEmoji-OFL.txt` and included in Linux packages.

Voice is encrypted between each person and the server, not end to end: the relay decrypts every packet and encrypts it again for each listener, so whoever runs the server can listen to calls. It does not decode or mix the sound. Every packet names its stream type and codec. On Linux, ALSA is loaded at run time and is optional. On Windows, calls use the system audio service (WASAPI).

The microphone and **Hear yourself** use the same path. RNNoise suppression, on by default and optional, runs on two 10 ms blocks at a time. The app then levels speech, applies the microphone volume slider, limits peaks and encodes a 20 ms frame of mono Opus at 48 kHz. Each listener keeps a jitter buffer and Opus decoder per speaker, uses the decoder to cover short gaps, and mixes the speakers locally.

Up to four people may each share a screen with the voice channel. Each screen has its own VP8 stream and the same encryption boundary as voice. Listeners decode the screens locally. Stopping one share leaves the others and voice running. Clicking a screen covers the whole window, sidebars included, with that one picture in its 16:9 proportions under a single bar. The bar keeps the microphone, camera and sharing controls in reach, because the sidebar is hidden. **Full screen** keeps the same view and asks the system for the whole display. Escape or a button steps back: full screen, then window, then the grid. Leaving the view, stopping the share, or ending the call restores the window's previous full-screen state. Messages behind the picture count as unseen.

### Floating sharing controls

On X11 and Windows, a small window appears when the first local screen frame arrives after the server accepts the share. Drag **Sharing** to move it. Hover over either icon to see its action in the same space. **Stop sharing** keeps the call running. **Leave voice** ends both. When the window has keyboard focus, Tab moves between the grip and buttons, the arrow keys move the grip and Enter activates a button.

On X11, sharing an individual window reads its XComposite pixmap, so the separate controls stay out of that picture. A monitor or region share reads pixels from the root window with `xcb_get_image`. **Viewers can see the controls** where they overlap the captured area. Move them outside that area when possible. The window manager decides whether to honour the above, focus and taskbar hints.

Windows requests capture exclusion [before showing the controls](WINDOWS.md). On Wayland, ordinary application windows cannot request a permanent layer above other apps. Hearth uses only the existing in-app controls there, including when `DISPLAY` also points to XWayland. The in-app controls also remain available if the desktop cannot open the floating window.

Game sharing is planned as its own session with per-person view, controller and keyboard/mouse grants, revocable by the host.

## Window icon

Hearth's mark is `assets/icon/hearth.svg`; run `tools/render-icon.sh` to regenerate the hicolor PNG sizes and `apps/hearth/hearth.ico` from it. On Linux the app embeds the 16 to 256 pixel PNGs, decodes them, and sets `_NET_WM_ICON` on its own X11 window (found by `_NET_WM_PID` and `WM_CLIENT_MACHINE`) after the window opens. This runs on its own thread and X11 connection. Failure is ignored, and closing Hearth waits at most half a second for a stalled X server. Linux packages, and `hearth-linux-desktop-files.tar.gz` in each release, also carry `share/applications/hearth.desktop` and hicolor PNG and scalable icons. `install-desktop.sh` copies them to the user's data folder and points `Exec` at the program it is given, or at `hearth` beside it; a distribution package that puts `hearth` on `PATH` can use the files as they are. Wayland is limited: Blood 0.0.25 sets the app id to `hearth` but cannot set `xdg_toplevel_icon_v1`, so the compositor takes the icon from the installed desktop entry and a standalone binary shows a generic icon. On Windows the multi-size ICO is embedded as resource group 1, which supplies the window and File Explorer icon.

## Desktop notifications

Linux sends native notifications through the freedesktop.org `org.freedesktop.Notifications` D-Bus service on a background worker, using a descriptor to wake the window. Notifications are shown only while Hearth is unfocused and desktop notifications are enabled, never for the user's own messages, history pages or reconnect replays. Profile settings has a persisted desktop notifications toggle, enabled by default on Linux and stored beside the message sound toggle in `settings.json`; both stage changes and save or cancel together. The notification requests that the daemon suppress its own sound so Hearth's message chime is the only one. The message chime is skipped when the incoming message is already visible: the window is focused, the server and conversation are shown, no overlay or enlarged video covers them, the message pane is at the end of its timeline, and in a narrow window an open thread does not cover the main conversation. The summary names the conversation and the body names the author; message text is never sent. Markup in the body is escaped before it reaches the service. Notifications are resolved only from the current unique owner of the service and the standard object path, and bindings are dropped when the owner changes, the connection closes or an id is reused.

Selecting a notification switches servers if needed, opens the channel's main timeline and sidebar, then opens a thread when the message is a reply. The normal overlay dismissal runs first, wiping secrets and stopping voice settings meter and loopback while keeping composer drafts.

On X11 the click asks the window manager to activate and raise this process's window. Wayland is limited: Blood 0.0.25's native Wayland host does not expose an activation token or an `xdg_activation_v1` request for its surface, and a separate Wayland connection cannot attach that surface to an activation token. Hearth therefore navigates and leaves raising the window to the compositor, without private ABI or offsets. Windows and other systems have no notification adapter yet and build with a no-op layer. The native adapter test is `tools/test-notify-linux.sh`.

## End-to-end encryption

Every direct and group channel is sealed; community channels stay readable by the server. The encryption uses sender keys with a version byte so MLS can replace the method later.

Each device has an Ed25519 identity key, a signed X25519 agreement key and one-time X25519 keys. Private keys never leave the device. The sending device creates a chain key per sealed channel; it steps forward with HKDF and messages are signed with Ed25519. Eligible devices receive starts in encrypted letters. Resend and later hand-over letters rely on the agreement key without a one-time key. Messages use ChaCha20-Poly1305. Associated data binds channel, thread, author, device, key ID and chain index, and for edits also the message ID. Reactions are encrypted and grouped by the client after opening.

Channel `epoch` grows when members or their devices change, and the server refuses stale keys (`StaleEpoch`). Senders create a new start when the epoch or eligible set changes, after 500 messages, or after 7 days. A direct chat waits for the other person to have an eligible device. A group can send if at least one other member has an eligible device; the window and CLI identify any members without one. New members and omitted devices do not receive prior starts. To send retained history to your own new device, check the new device’s code on the old device and check the old device’s code on the new one. The new device also needs the historical signers' public records. The client stores keys rather than a message database. Missing keys, expired recovery records or the loss of every history holder can make earlier messages unavailable.

First use is accepted, both people can compare a safety number, and a new or changed device shows a notice in the conversation. The server still sees membership, group name, times, sizes, thread and quote IDs, and the mention list supplied by the sender. Server search, moderation by reading, link scanning and compliance export are not possible in sealed channels. A bot must be a member with its own keys. Calls in direct messages and groups are not in v1.

## Console

The desktop opens in Soot. The sun in the sidebar switches to Paper for the session, and the moon switches back. Geist Mono sets the conversation text. The Hearth name and section headings use Doto with round dots.

The desktop embeds static instances made with fontTools 4.69.1 from Google Fonts: [Geist Mono 1.701](https://github.com/google/fonts/tree/48177d4aa431916eb111dd0c75a44bda435a71af/ofl/geistmono) at weights 400 (regular and italic) and 600 and [Doto 1.000](https://github.com/google/fonts/tree/638909beadb2b3ed442b5c248750684d1ef91263/ofl/doto) at weight 700 with `ROND=100`. The source licences live alongside the fonts in `assets/fonts`.

At 1,100 points or wider, the right pane shows voice and members. Opening a thread replaces the pane with replies. The panel button hides it for more writing space. Ctrl+K opens the conversation switcher at any width.

The globe opens the voice room. Its meter follows the sound sent to the speakers, and the dial adjusts playback volume. A screen share or camera takes priority over the globe in the room. An orange dotted soundwave marks each person speaking. The member list shows up to 64 people known to the client, grouped by presence. Browse members opens the searchable list.

Tab and Shift+Tab scroll the call controls and member list into view. Direct chats show their encryption status in the conversation header. Hiding the panel keeps the draft and any selected message text.

## Security status

Hearth is a prototype. The cryptography comes from Blood's `std.crypto` behind one internal interface and is tested with published vectors, but `std.crypto` is unaudited and is not for production use. End-to-end encryption is accepted for this prototype because of that limitation. The server can read community channels. In sealed channels the server can still see the metadata listed above. The client does not auto-fetch remote media; images and video load on click.
