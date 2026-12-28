Plain executables, no installer. Download the one for your computer and run it.

| Computer | Desktop app | Command line client | Server |
|---|---|---|---|
| Windows 11, Intel or AMD | `hearth-windows-x86_64.exe` | `hearth-cli-windows-x86_64.exe` | not available |
| Linux, Intel or AMD | `hearth-linux-x86_64` | `hearth-cli-linux-x86_64` | `hearthd-linux-x86_64` |
| Linux, ARM | `hearth-linux-arm64` | `hearth-cli-linux-arm64` | `hearthd-linux-arm64` |

**Windows:** the programs are not signed, so Windows may show "Windows protected your PC". Choose **More info**, then **Run anyway**. The Windows app is new and experimental.

**Linux:** make the file executable first with `chmod +x FILE`. It needs a system as new as Ubuntu 24.04. The desktop app also uses the system's Vulkan driver and its Wayland, X11, font and sound libraries, which most desktops already have.

The desktop app contains the Noto Emoji font, licensed under the [SIL Open Font License 1.1](https://openfontlicense.org).
