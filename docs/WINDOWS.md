# Windows

An experimental build of the desktop app and command line client for 64-bit Intel and AMD PCs with Windows 11. It has run under Wine only, not yet on a real Windows PC.

## Use it

Copy the folder to the PC and open `hearth.exe`. It needs no installer and no extra files. The programs are not signed, so Windows may show "Windows protected your PC"; choose **More info**, then **Run anyway**. Allow microphone access for desktop apps in Settings, under Privacy & security, Microphone.

Accounts, keys and settings are kept in `%LOCALAPPDATA%\Hearth`. Deleting that folder signs the PC out and removes its encryption keys.

Each server folder has one `session.json` and one lock shared by the desktop and CLI. Keys are under `accounts/<user ID>/<device ID>/keys.log`; comparisons are under `accounts/<user ID>/verified.json`. A matching legacy login is migrated by copying the keys and comparisons before replacing `session.json`. The original files are kept. Windows uses the directory's inherited access controls rather than Unix mode bits. If you pass `--state` to the CLI, use a directory that other users cannot access.

Playing video links inside the app needs ffmpeg and has not been tried on Windows; they can be opened in the browser instead. The server does not build for Windows.

## Build it

The build runs on Linux with Blood 0.0.25 and an [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases) release that uses UCRT:

```sh
export LLVM_MINGW=/path/to/llvm-mingw
blood pkg fetch
tools/windows/package.sh
```

The programs land in `bin/windows`. The script fails if either one needs a library that Windows does not include.

`tools/windows/clang` lets Blood, which expects Microsoft's compiler and SDK, use llvm-mingw's open source headers and libraries. The headers in `tools/windows/include` replace the few that contain inline assembly, which Blood refuses in packages.

## How it differs from Linux

| Part | Linux | Windows |
|---|---|---|
| Sound | ALSA | WASAPI, in `pkg/sound/wasapi_win.c` |
| Waking the window for new messages | The window watches a socket | `link.Nudge` signals the window |
| Trusted certificates | The system bundle | The Windows store, plus the two Let's Encrypt roots, which a new PC may not have fetched yet |
| Opening links | `xdg-open` | `rundll32 url.dll,FileProtocolHandler` |
| Emoji font | Memory | A copy in the data folder, rewritten if it changes |
