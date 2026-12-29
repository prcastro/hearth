# 57: Sharing several screens in a voice call

[Issue 19](https://github.com/prcastro/hearth/issues/19) needs a conversation to continue while several people show each other their work. The next source is a webcam. Playing a game together adds a much tighter latency budget and an entirely different permission: controlling someone else's computer.

## Decision

Use a separate VP8 track for each presenter alongside Opus on the existing encrypted UDP connection. Keep membership and publishing rights on the WebSocket. One sender uploads once, regardless of the size of the audience. The server checks membership and forwards encoded packets to the other callers. Nobody needs to install a second server, expose another port or disclose a home IP address to a peer.

The cost of this choice is ownership of packetization, loss recovery, pacing and rate control. It also preserves [the existing trust boundary](../DECISIONS.md#voice-and-streams): the server operator can see the screen and hear the conversation. A WebRTC endpoint cannot join this protocol directly.

## What other chat clients do

**Discord combines standards and proprietary infrastructure.** Its [media architecture](https://discord.com/blog/how-discord-handles-two-and-half-million-concurrent-voice-users-using-webrtc) describes an engine based on WebRTC, standard RTP media and codecs such as Opus and VP8. Browsers negotiate WebRTC sessions. The native path uses Discord's own signaling, UDP transport and encryption, and a selective forwarding unit (SFU) routes media in each call. See the [voice gateway protocol](https://docs.discord.com/developers/topics/voice-connections) for the public connection sequence; it does not specify every step in the desktop client.

Discord's [Go Live account](https://discord.com/blog/how-it-all-goes-live-an-overview-of-discords-streaming-technology) separates capture, encoding, rate adaptation and delivery to viewers. Platform and game integration, hardware encoding and frame dropping account for much of the work. Its newer [DAVE protocol](https://github.com/discord/dave-protocol/blob/main/protocol.md) uses MLS for group keys and encrypts encoded media frames across the SFU. This is a different layer from protecting the transport to the relay. Hearth does not implement DAVE.

| Open-source example | What matters here |
|---|---|
| [Element Call](https://github.com/element-hq/element-call/blob/main/playwright/widget/screen-share.test.ts) | Its group call test checks two concurrent shares and two indicators. MatrixRTC handles the call; LiveKit forwards media. Test from a third participant's window. |
| [Jitsi Meet](https://github.com/jitsi/jitsi-meet/blob/master/tests/specs/media/desktopSharing.spec.ts) | Separate camera and screen tiles can coexist for one person. [Jitsi Videobridge](https://github.com/jitsi/jitsi-videobridge/blob/master/doc/allocation.md) budgets bandwidth for each receiver and prioritizes the selected source. |
| [Stoat](https://github.com/stoatchat/self-hosted) and [Fluxer](https://github.com/fluxerapp/fluxer/blob/main/fluxer_docs/src/content/docs/voice/index.md) | Both illustrate adopting a separate LiveKit service for voice and video. Its [network requirements](https://docs.livekit.io/home/self-hosting/ports-firewall/) and client SDKs become part of the installation. |
| [MiroTalk SFU](https://docs.mirotalk.com/mirotalk-sfu/self-hosting/) | [mediasoup](https://mediasoup.org/documentation/v3/mediasoup/design/) forwards RTP and can select layers per viewer. The application still owns signaling, subscription policy and the user interface. |

## Transport alternatives

* **[WebRTC](https://www.w3.org/TR/webrtc/) with an SFU** is the strongest alternative. It provides interoperable browser media, ICE, DTLS-SRTP, feedback, retransmission and implementations of congestion control. A mesh multiplies the presenter's upload by the number of viewers. An SFU avoids that, at the cost of embedding a large media stack or deploying another service. Revisit LiveKit or a WebRTC gateway for browsers, networks that require TURN, adaptive layers or large webcam grids.
* **[QUIC DATAGRAM](https://www.rfc-editor.org/rfc/rfc9221)** offers secure, congestion-controlled, unreliable delivery alongside streams. **[WebTransport](https://www.w3.org/TR/webtransport/)** exposes similar primitives to the browser. We would still have to define frame boundaries, deadlines, recovery and forwarding, while migrating the existing media endpoint. **[Media over QUIC](https://datatracker.ietf.org/doc/draft-ietf-moq-transport/)** addresses publish/subscribe delivery and relays. Its object and group model is interesting for large broadcasts; the protocol is still evolving.
* **[SRT](https://github.com/Haivision/srt)** and **[RIST](https://vsf.tv/technical_recommendations.shtml)** suit contribution links with a retransmission budget. A many-way conversation still needs a room server, and waiting for retransmissions competes with interactivity. A reliable WebSocket has a similar problem: late bytes hold up newer frames.

## What to bound and what to measure

[VP8](https://www.rfc-editor.org/rfc/rfc6386) is one of the [WebRTC baseline codecs](https://www.rfc-editor.org/rfc/rfc7742). libvpx gives the native clients a portable real-time encoder and decoder without a runtime FFmpeg dependency for calls. H.264 has wider hardware acceleration; encoder availability and licensing vary by platform. AV1 software encoding is costly for a participant also decoding several other screens. Keeping the codec outside capture and the relay leaves room for negotiation later.

Four 720p tracks at a target 1.2 Mbit/s each mean roughly 4.8 Mbit/s of compressed video for a spectator, plus headers and recovery data. With 25 callers the server could send 4 × 24 × 1.2 = 115.2 Mbit/s before overhead. That is a sizing example, not a measured maximum. One decoded RGBA frame is about 3.5 MiB. Limit concurrent publishers, fragment counts, decoder dimensions and pending frames; pace video after audio. The [wire format](../PROTOCOL.md#screen-sharing) adds one recovery packet per group of up to eight data packets for multi-packet frames. Keyframes let a late or lossy viewer start again without blocking the other viewers.

Fixed pacing cannot tell us what a particular connection can sustain. Under sustained loss, measure missed voice deadlines, time to first frame and stalls before increasing the limits. Next steps for congested links are receiver reports and keyframe requests, then adapting rate or layers per viewer. The local [three-client proof](../../tools/prove-screens.sh) checks motion and speech continuity. It cannot predict Internet latency.

## The next two features

* **Webcam:** add an independent, permissioned camera source and publication ID; keep the screen active when the camera turns off. Reuse the encoder, reassembly, per-track decoder and gallery. Negotiate resolution and frame rate separately. Use the [camera portal](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.Camera.html) where available, and preserve the separate voice microphone.
* **Remote co-op:** keep the [game session](16-game-streaming.md) distinct. Steam's [Remote Play Together](https://partner.steamgames.com/doc/features/remoteplay) describes the user-visible sharing of controllers. [Sunshine](https://docs.lizardbyte.dev/projects/sunshine/latest/md_docs_2configuration.html) illustrates host-side encoding and virtual controllers. Start with a hardware-accelerated 60 fps path, measure controller-to-display time, and drop late frames. Use independent, revocable host grants for each virtual controller. Sequence input state, handle feedback such as rumble, and release every button and axis on disconnect or revocation. [WebRTC data channels](https://www.rfc-editor.org/rfc/rfc8831) offer unordered and partially reliable delivery if that transport is adopted. Viewing a screen never grants input, system audio or clipboard access.
