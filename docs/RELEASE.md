Plain executables, no installer. Download the one for your computer and run it.

| Computer | Desktop app | Command line client | Server |
|---|---|---|---|
| Windows 11, Intel or AMD | `hearth-windows-x86_64.exe` | `hearth-cli-windows-x86_64.exe` | not available |
| Linux, Intel or AMD | `hearth-linux-x86_64` | `hearth-cli-linux-x86_64` | `hearthd-linux-x86_64` |
| Linux, ARM | `hearth-linux-arm64` | `hearth-cli-linux-arm64` | `hearthd-linux-arm64` |

**Voice and screen sharing:** upgrade the server and all callers together. Join a voice channel and choose **Share screen**. Everyone in the call can see what you choose. The server operator can also see it.

**Windows:** the programs are not signed, so Windows may show "Windows protected your PC". Choose **More info**, then **Run anyway**. The Windows app is new and experimental.

**Linux:** make the file executable first with `chmod +x FILE`. It needs a system as new as Ubuntu 24.04. The desktop app also uses the system's Vulkan driver and its Wayland, X11, font and sound libraries, which most desktops already have. To present on Wayland, the desktop needs its ScreenCast portal and PipeWire, which most include.

**Desktop updates:** keep the app in a folder you own. When a newer stable release is available, click the **down arrow** at the bottom of the community bar to download, verify and restart Hearth. This ends active calls. On Windows the previous executable stays beside the new one as a `.old` backup.

Hearth is licensed under the [MIT License](https://github.com/prcastro/hearth/blob/main/LICENSE). The desktop app contains the Noto Emoji font, licensed under the [SIL Open Font License 1.1](https://openfontlicense.org). The app also includes libopus, RNNoise and libvpx, and the Linux app includes code from PipeWire's headers. See `Opus-COPYING.txt`, `RNNoise-COPYING.txt`, `libvpx-LICENSE.txt`, `libvpx-PATENTS.txt` and `PipeWire-COPYING.txt` alongside the executables.
