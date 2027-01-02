# Hearth

A group chat you host yourself, in the spirit of Discord and Slack. The server is one small program with one database file. The native desktop app and the server are written in [Blood](https://github.com/anomalyco/blood).

![Hearth Console with a conversation, voice controls and community members](docs/images/chat.png)

> **This is a prototype.** Private chats are end-to-end encrypted, but the encryption has not passed an independent review. Do not use Hearth for anything private yet.

## What works

- **Channels, direct messages and group chats,** with threads, mentions, reactions and community custom reactions, quotes, edits and unread marks
- **Console:** open the settings gear beside your name and choose **Use light theme** (Paper) or **Use dark theme** (Soot). On wide windows, the right pane shows your call alongside a conversation. Click the globe to open the call or turn the dial to adjust playback volume. A thread takes the place of that pane until you close it.
- **Forward and Copy link** in the message’s **…** menu
- **Rich text:** tables, lists, highlighted code, linked images and video that load only when you click
- **Select and copy message text:** drag within a message to highlight the words as shown, then press **Ctrl+C** or **Cmd+C**. Table cells copy with tabs and rows with new lines. The message box keeps its own selection.
- **Image messages:** click the plus button and choose a PNG or JPEG (up to 8 MiB and 16 megapixels), or copy an image and press **Ctrl+V** in the message box. Preview the resized copy and select **Send image**. If the clipboard also holds text, the text is pasted. On Wayland, pasting an image depends on the desktop sharing it with X11 apps. Community members need **Attach files** permission. Use the up arrow or Enter to send text.
- **Voice channels:** the center pane lists everyone in the channel. An orange soundwave marks who’s speaking. Select a person to adjust their volume or send a direct message. Live video appears above the list.
- **Voice settings:** click the gear at the bottom of the sidebar and choose **Voice settings**. Hearth adjusts speech levels automatically. **Noise suppression** starts on to reduce fan and keyboard noise, and adds about 20 ms. Use **Hear yourself** to check the result, and turn suppression off if it cuts sounds you want to keep.
- **Video in calls.** Join a voice channel and use **Share screen** or **Turn on camera**. A call carries four live videos in total, screens and cameras together; one person can share a screen and a camera at once. Click a video to see only that one, as wide as the Hearth window allows in its real proportions. **Full screen** gives it the whole display. Escape leaves full screen, then returns to the call, as does **Back to call**. **Stop sharing** and **Turn off camera** keep you in the call. The camera opens only for the preview you asked for or while it is on, and closes when you cancel the preview, turn it off, leave or lose the call, or join another call. Leaving or losing the connection ends the share. Microphone mute leaves video running. Cameras use V4L2 on Linux and Media Foundation on Windows.
- **Roles and permissions,** per community and per channel
- **Custom reactions:** in the community menu, open **Roles** and turn on **Upload reactions** for a role. Members with that role can open **Custom reactions**, enter a name, choose a PNG or JPEG and select **Add reaction**. **Manage community** lets people add and remove reactions.
- **Several servers in one window,** standing alone or linked through a central server
- **A command line client** for scripts, bots and tests

Not built yet: general file sharing, search, game streaming, and apps for macOS and phones. A Windows app builds from Linux but has not been tried on a real Windows PC yet; see [WINDOWS.md](docs/WINDOWS.md).

Sharing a screen or camera requires **Speak** permission. Only the picture is shared; the microphone works as usual. On X11, sharing a window requires the Composite extension. On Wayland, choose the source in the system screen picker. That path needs the desktop's ScreenCast portal and PipeWire, which most Wayland desktops include. Watching a share needs neither.

| Voice channel | Quick switcher |
|---|---|
| ![Four people in a voice channel, with mute, deafen, settings and hang-up controls beside your name](docs/images/call.png) | ![Finding a channel or person by name](docs/images/switcher.png) |

Compare voice channels before joining, during a call and with live video in Soot and Paper: [1440×900](docs/images/voice-wide.png) · [720×480](docs/images/voice-narrow.png).

![Choosing between two servers linked to one central server](docs/images/fleet.png)

*The first three pictures show sample content; the last one is three real servers on one machine.*

## Share a message

- **Forward** sends a separate copy to another channel or an existing DM or group chat on this server. Choose a destination, check the audience, then select **Forward**. A copy of a private message in a community channel is not encrypted: everyone who can read the channel and the server can read it. Private copies follow the same device checks as ordinary messages, and the destination group shows which members were left out. Forwarded copies keep the original formatting and images without sending new mention notifications. You can delete a copy, but you can’t edit it. Later edits and deletions of the original won’t change it.
- **Copy link** puts a Hearth link on the clipboard. Paste it into a conversation to preview the first link in the draft. When you send it, each reader sees an excerpt only if they can read the original. This works across communities and between servers in the same fleet when the reader is signed in to both with the same account. A link can’t grant access or connect anyone to a server.

## Soundboard

Join a voice channel and open **Soundboard** in the call controls. Choose **Play** beside a sound to play it for everyone in the call, including yourself. You need Speak permission. You can keep your microphone muted. The channel can play one sound every two seconds. Deafen and **Mute everyone else** silence clips for you.

With the **Add sounds** permission, enter a unique name, choose an MP3 or WAV file and press **Upload**. Turn the permission on for a role in the community’s **Roles** window; it starts off for everyone. Community managers can always upload. Names can use up to 32 characters: A–Z, a–z, numbers, spaces, hyphens and underscores. Use an MP3 or a 16-bit PCM WAV at 8–96 kHz, mono or stereo, up to two seconds and 1 MiB.

The community shares up to 16 sounds across its channels. Choose **Refresh** to see changes from other callers. To delete a clip for everyone, choose **Remove** and confirm. This needs **Manage community**.

![Soundboard with four community sounds and the controls for uploading a sound file](docs/images/soundboard.png)

## Small and fast

| | |
|---|---|
| Server program | 7.8 MB |
| Desktop app, with its fonts, Twemoji artwork, Opus, RNNoise and libvpx | 16.7 MB |
| Server memory, 1,000 people connected | 23 MB |
| Server memory, 10,000 people connected | 111 MB |
| Delivery to 10,000 people at 20 messages a second | half within about 9 ms, 99% within about 15 to 27 ms |

Measured on one 16-core ARM Linux machine with release builds; the test clients ran on the same machine, so there is no network delay in these numbers. See [MEASUREMENTS.md](docs/MEASUREMENTS.md) for stripped sizes and [PERFORMANCE.md](docs/PERFORMANCE.md) for the load test.

## Try it

You need Linux, Blood 0.0.25, Clang 19 or newer, CMake, Make and curl. `lld` is used when installed and makes builds faster. The first desktop build downloads and checks pinned sources for Opus, RNNoise (including the suppression model), libvpx and dr_mp3, and links them into the app. It also downloads the PipeWire headers.

```sh
export PATH="$HOME/.blood/toolchains/v0.0.25:$PATH"
export BLOOD_CC="$PWD/tools/cc"

blood pkg fetch
tools/build.sh --release
```

Start a server and open the app:

```sh
bin/hearthd --listen 127.0.0.1:8080 --data-dir ./hearth-data --name Home
bin/hearth ws://127.0.0.1:8080/gateway
```

The server prints an admin invite the first time it starts. Choose **New here? Create an account** in the app and paste it there.

## Desktop updates

Standalone Windows and Linux releases check GitHub at startup and every six hours until they find a newer stable version. Only then does a **down arrow** appear at the bottom of the community bar. Click it when you're ready to leave any active call. A spinner replaces the arrow while Hearth downloads the executable. Hearth verifies the file's size and SHA-256 digest, replaces the executable and restarts. If the update fails, hover over the arrow for details and click it to retry.

Keep the executable in a folder you own. Updates use [public GitHub releases](https://github.com/prcastro/hearth/releases) and need no account or token. Hearth trusts GitHub's release metadata over HTTPS; there is no separate publisher signature.

**Package maintainers:** use `HEARTH_AUTO_UPDATE=0 tools/build.sh --release` to disable both checks and installation. See [build options and offline testing](docs/BUILD.md#desktop-updates).

## Host it

[`tools/`](tools) has a systemd unit, a Dockerfile and an example Caddy configuration.

- **On the internet,** put Hearth behind a proxy that handles HTTPS, and name the proxy in `trusted_proxy`. The server refuses to listen publicly without encryption unless you set `allow_plain`.
- **Voice, screen and camera sharing** use one UDP port. Upgrade the server and callers together. [DEPLOY.md](docs/DEPLOY.md) covers bandwidth, virtual machines, Docker and Fly.io.
- **Back up** with `hearthd backup FILE`. Do it before every upgrade: a newer database cannot be opened by an older version.
- **Link several servers** with [FLEET.md](docs/FLEET.md).

## What the server can see

- **Community channels:** everything. They are not end-to-end encrypted.
- **Private chats:** not the text, by design, but it does see who talks to whom, when, and how much.
- **Voice calls and shared video:** encrypted on the way. Whoever runs the server can listen and see shared screens and cameras.

## How it is built

The rules sit in the middle and never touch a socket, file or database directly; those are plugged in at the edges. Three programs share one set of packages:

| Path | What it is |
|---|---|
| `apps/hearthd` | The server |
| `apps/hearth` | The desktop app for Linux and, experimentally, Windows |
| `apps/hearth-cli` | The command line client |
| `pkg/` | The shared parts: protocol, chat rules, storage, encryption, voice |

Start with [ARCHITECTURE.md](docs/ARCHITECTURE.md). Then [DESIGN.md](docs/DESIGN.md) says how each part behaves, [DECISIONS.md](docs/DECISIONS.md) why, and [PROTOCOL.md](docs/PROTOCOL.md) what goes over the wire.

## Work on it

Before changing code, read [CODING_STANDARDS.md](CODING_STANDARDS.md) for Hearth’s desktop components, package boundaries, Blood conventions and tests.

To [test screen sharing without a desktop](docs/BUILD.md#test-screen-sharing-without-a-desktop), run `tools/prove-screens.sh`. It records three clients on a local server and checks for motion and voice audio. [Test cameras without hardware](docs/BUILD.md#test-cameras-without-hardware) with `tools/prove-cameras.sh`.

```sh
tools/check.sh           # type check, lint and all tests
blood test pkg/wire      # the tests of one package
tools/build.sh --dev     # faster builds, into bin/<app>-dev
tools/prove-window.sh    # drives the real app against a real server
tools/test-update.sh     # exercises download, retry, replacement and restart offline
```

## Licences

Hearth is licensed under the [MIT License](LICENSE). The bundled [Geist Mono](assets/fonts/GeistMono-OFL.txt), [Doto](assets/fonts/Doto-OFL.txt) and [Noto Emoji](assets/fonts/NotoEmoji-OFL.txt) fonts use the SIL Open Font License 1.1. Color emoji artwork comes from [Twemoji](https://github.com/jdecked/twemoji) by Twitter and contributors, licensed under [CC BY 4.0](assets/emoji/LICENSE-GRAPHICS.txt); version, source and checksum are in [assets/emoji/README.md](assets/emoji/README.md). The desktop app includes [Opus](licenses/Opus-COPYING.txt) and [RNNoise](licenses/RNNoise-COPYING.txt) under BSD licences, and [dr_mp3](https://github.com/mackron/dr_libs), which is in the public domain.
