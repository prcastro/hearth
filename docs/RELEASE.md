Plain executables, no installer. Download the one for your computer and run it.

| Computer | Desktop app | Command line client | Server |
|---|---|---|---|
| Windows 11, Intel or AMD | `hearth-windows-x86_64.exe` | `hearth-cli-windows-x86_64.exe` | not available |
| Linux, Intel or AMD | `hearth-linux-x86_64` | `hearth-cli-linux-x86_64` | `hearthd-linux-x86_64` |
| Linux, ARM | `hearth-linux-arm64` | `hearth-cli-linux-arm64` | `hearthd-linux-arm64` |

**Voice:** upgrade all callers together. This version uses Opus. Older clients using G.722 cannot hear these calls or be heard in them.

**Windows:** the programs are not signed, so Windows may show "Windows protected your PC". Choose **More info**, then **Run anyway**. The Windows app is new and experimental.

**Linux:** make the file executable first with `chmod +x FILE`. It needs a system as new as Ubuntu 24.04. The desktop app also uses the system's Vulkan driver and its Wayland, X11, font and sound libraries, which most desktops already have.

**Desktop updates:** keep the app in a folder you own. When a newer stable release is available, click the **down arrow** at the bottom of the community bar to download, verify and restart Hearth. This ends active calls. On Windows the previous executable stays beside the new one as a `.old` backup.

Hearth is licensed under the [MIT License](https://github.com/prcastro/hearth/blob/main/LICENSE). The desktop app contains the Noto Emoji font, licensed under the [SIL Open Font License 1.1](https://openfontlicense.org). The app also includes libopus and RNNoise. Their BSD notices are in `Opus-COPYING.txt` and `RNNoise-COPYING.txt` alongside the executables.
