# Windows

An experimental build of the desktop app and command line client for 64-bit Intel and AMD PCs with Windows 11. It has run under Wine only, not yet on a real Windows PC.

## Use it

Copy the folder to the PC and open `hearth.exe`. It needs no installer and no extra files. The executable carries the Hearth icon for the window, taskbar and File Explorer. The programs are not signed, so Windows may show "Windows protected your PC"; choose **More info**, then **Run anyway**. Allow microphone access for desktop apps in Settings, under Privacy & security, Microphone.

Accounts, keys and settings are kept in `%LOCALAPPDATA%\Hearth`. Deleting that folder signs the PC out and removes its encryption keys.

Each server folder has one `session.json` and one lock shared by the desktop and CLI. Keys are under `accounts/<user ID>/<device ID>/keys.log`; comparisons are under `accounts/<user ID>/verified.json`. A matching legacy login is migrated by copying the keys and comparisons before replacing `session.json`. The original files are kept. Windows uses the directory's inherited access controls rather than Unix mode bits. If you pass `--state` to the CLI, use a directory that other users cannot access.

Stable standalone builds check for desktop updates. Keep the executable in a writable directory. Clicking the down arrow in the community bar moves the running executable to a sibling `.old` file and puts the verified download in its place. If that fails, Hearth tries to move the old file back. Existing backups are left alone, so later backups may have a numeric suffix. You can remove backups after confirming the new version works.

Playing video links inside the app needs ffmpeg and has not been tried on Windows; they can be opened in the browser instead. The server does not build for Windows.

In a voice channel, **Share screen** uses GDI to share the primary display or a chosen region. A region includes any window or notification that appears there. Individual window capture is unavailable on Windows. This capture path has been cross-compiled only.

The sharing controls use Blood's `FloatingPanel` (`WS_EX_TOPMOST`, `WS_EX_NOACTIVATE`, `WS_EX_TOOLWINDOW`). Before showing it Hearth sets `screen_share_private`, which asks Windows for [WDA_EXCLUDEFROMCAPTURE](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setwindowdisplayaffinity). This depends on desktop composition and Windows capture support. The request can fail. Exclusion from Hearth's GDI `BitBlt` capture, focus and movement still need verification on Windows 11. Do not rely on the controls being invisible to viewers.

**Turn on camera** uses Media Foundation (`MFEnumDeviceSources`, `IMFSourceReader` with `MFVideoFormat_RGB32`) and opens the device only for the preview or a confirmed live camera. It needs camera access for desktop apps in Settings, under Privacy & security, Camera; when Windows denies access, Hearth shows a camera start problem instead of a picture. Media Foundation is loaded when a camera is first listed, so Hearth still starts on Windows N editions without it. Pictures arrive on a callback, so a stalled camera can always be turned off. The camera code has run under Wine against a fake device only, not on a real Windows PC or camera. The synthetic test camera is limited to test builds and never appears in release packages.

Choosing an image or a soundboard MP3 or WAV file uses the Windows common item dialog, owned by the Hearth window and run on a worker thread so the app keeps running. This path has been cross-compiled only.

## Build it

The build runs on Linux with Blood 0.0.25, CMake, Make, curl and an [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases) release that uses UCRT. The packaging script builds and links Opus, RNNoise, libvpx and dr_mp3 for Windows:

```sh
export LLVM_MINGW=/path/to/llvm-mingw
blood pkg fetch
tools/windows/package.sh
```

The programs land in `bin/windows`. The script fails if either one needs a library that Windows does not include.

`tools/windows/clang` lets Blood, which expects Microsoft's compiler and SDK, use llvm-mingw's open source headers and libraries. The headers in `tools/windows/include` replace the few that contain inline assembly, which Blood refuses in packages.

## Test updates offline

On the Linux build host, run `tools/windows/package.sh --test-update` with the same `LLVM_MINGW` setting. Copy `bin/update-test` to Windows and run `.\test-update.exe fixture.exe` inside it. Windows needs nothing installed. Add `--manual` to click the arrow yourself and see the spinner. The test uses an isolated folder and checks the backup, replacement and restart. The fixture is only for testing.

## How it differs from Linux

| Part | Linux | Windows |
|---|---|---|
| Sound | ALSA | WASAPI, in `pkg/sound/wasapi_win.c` |
| Waking the window for new messages | The window watches a socket | `link.Nudge` signals the window |
| Trusted certificates | The system bundle | The Windows store, plus the two Let's Encrypt roots, which a new PC may not have fetched yet |
| Opening links | `xdg-open` | `rundll32 url.dll,FileProtocolHandler` |
| Choosing an image or sound | Portal file dialog, with a file browser for images or path entry for sounds if unavailable | `IFileOpenDialog` |
| Emoji font | Memory | A copy in the data folder, rewritten if it changes. Twemoji color PNGs are packed into the binary on both systems; Noto stays the fallback |
