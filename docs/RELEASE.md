**New in 0.6.0: Console.** On wide windows, see who's around, mute yourself, or adjust call volume while reading a conversation. An orange soundwave marks who's speaking. Click the dotted globe to open the voice room. Threads replace the voice and members pane until you close them. The sun or moon beside Hearth switches between Soot and Paper for the session.

Plain executables, no installer. Download the one for your computer and run it.

| Computer | Desktop app | Command line client | Server |
|---|---|---|---|
| Windows 11, Intel or AMD | `hearth-windows-x86_64.exe` | `hearth-cli-windows-x86_64.exe` | not available |
| Linux, Intel or AMD | `hearth-linux-x86_64` | `hearth-cli-linux-x86_64` | `hearthd-linux-x86_64` |
| Linux, ARM | `hearth-linux-arm64` | `hearth-cli-linux-arm64` | `hearthd-linux-arm64` |

**Voice and screen sharing:** upgrade the server and all callers together. Join a voice channel and choose **Share screen**. Everyone in the call can see what you choose. The server operator can also see it.

**Time-outs:** upgrade the server and the desktop app together. If only one of them is new, **Timeout one hour** reconnects the app and sets no time-out.

**Going back to 0.4.1 or older:** version 0.4.2 changes the file that keeps your keys. Update the desktop app and the command line client together. After you send a private message with the new version, older versions can't sign in to that account and say "Hearth couldn't read or save your keys". Your keys are still there: don't delete your data or remove the server. Install the newer version again, and it will open them.

**Windows:** the programs are not signed, so Windows may show "Windows protected your PC". Choose **More info**, then **Run anyway**. The Windows app is new and experimental.

**Linux:** make the file executable first with `chmod +x FILE`. It needs a system as new as Ubuntu 24.04. The desktop app also uses the system's Vulkan driver and its Wayland, X11, font and sound libraries, which most desktops already have. To present on Wayland, the desktop needs its ScreenCast portal and PipeWire, which most include.

**Linux app menu and icon:** download and unpack `hearth-linux-desktop-files.tar.gz`, then run `./install-desktop.sh PATH_TO_HEARTH` in the unpacked folder with the path of the desktop app. This adds Hearth to your app menu. On Wayland it is also what gives the window its icon. Keep the app where it is, or run the script again after moving it.

**Desktop updates:** keep the app in a folder you own. When a newer stable release is available, click the **down arrow** at the bottom of the community bar to download, verify and restart Hearth. This ends active calls. On Windows the previous executable stays beside the new one as a `.old` backup.

Hearth is licensed under the [MIT License](https://github.com/prcastro/hearth/blob/main/LICENSE). The desktop app contains Geist Mono, Doto and Noto Emoji, licensed under the [SIL Open Font License 1.1](https://openfontlicense.org), and color emoji artwork from [Twemoji](https://github.com/jdecked/twemoji) by Twitter and contributors, licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). The app also includes libopus, RNNoise and libvpx, and the Linux app includes code from PipeWire's headers. See `OFL.txt`, `Twemoji-LICENSE-GRAPHICS.txt`, `Twemoji-README.md`, `Opus-COPYING.txt`, `RNNoise-COPYING.txt`, `libvpx-LICENSE.txt`, `libvpx-PATENTS.txt` and `PipeWire-COPYING.txt` alongside the executables.
