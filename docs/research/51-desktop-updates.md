# 51 Desktop app updates

## Who installs updates?

[Zed](https://zed.dev/docs/update) downloads updates in the background and applies them on restart. [Firefox](https://support.mozilla.org/en-US/kb/update-firefox-latest-release) offers a restart action. Hearth checks for a release in the background and waits for a click on the down arrow in the community bar before it downloads or restarts. This lets people finish a call first.

[VS Code](https://code.visualstudio.com/docs/setup/linux) uses Linux package repositories. [Telegram](https://github.com/telegramdesktop/tdesktop/blob/master/Telegram/SourceFiles/core/update_checker.cpp#L1634-L1651) and [Firefox](https://github.com/mozilla-firefox/firefox/blob/main/browser/moz.configure#L1361-L1380) support builds that leave updates to the distributor. Hearth's equivalent is `HEARTH_AUTO_UPDATE=0` at build time.

## What gets installed?

The desktop app checks GitHub's [latest release](https://docs.github.com/en/rest/releases/releases#get-the-latest-release) at startup and every six hours until it finds a candidate. GitHub's latest release can move backwards. Compare the three version numbers locally and accept only a newer stable tag with exactly one uploaded asset for the running platform.

GitHub [returns an asset digest](https://github.blog/changelog/2025-06-03-releases-now-expose-digests-for-release-assets/) and [serves the binary by asset ID](https://docs.github.com/en/rest/releases/assets#get-a-release-asset). Construct the API URL locally, request the binary with `Accept: application/octet-stream`, and follow HTTPS redirects. Both requests use the public repository without credentials.

Size and SHA-256 detect a truncated or mismatched download. GitHub supplies both the digest and file, so a compromised publishing account or workflow could replace both. [Tauri](https://v2.tauri.app/plugin/updater/) illustrates a stronger model: pin a public key in the client and sign releases independently. That would require managing a separate signing key and planning for rotation.

## How is the executable replaced?

On Linux, stage a sibling of the running executable, preserve permissions, sync the file and [rename](https://man7.org/linux/man-pages/man2/rename.2.html) it over the original. The process keeps its old inode until exit. Recheck the inode before replacement to avoid overwriting another process's update.

Windows can [move](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-movefileexw) a running executable. Following [Syncthing](https://github.com/syncthing/syncthing/blob/3660f2d626960b46c4f299bbb63c4edcd0e4e2e1/lib/upgrade/upgrade_supported.go#L196-L214), Hearth renames it to a backup, then moves the staged file into place. The two moves leave a brief gap. If the second move fails, Hearth attempts to restore the backup. If interrupted between moves, the backup can be renamed manually.

The [offline test](../BUILD.md#test-offline) exercises both paths with a disposable app, a local release server and the real community bar.
