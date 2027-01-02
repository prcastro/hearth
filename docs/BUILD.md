# Building Hearth on a shared machine

Several agents build and test here at the same time. The [README](../README.md#try-it) has the toolchain setup and [CODING_STANDARDS.md](../CODING_STANDARDS.md) the code and test rules.

Run `tools/audio-libs.sh linux` before a direct `blood` build or test that includes `call`. It builds the pinned Opus, RNNoise, VP8 and MP3 libraries and unpacks the pinned PipeWire headers. `tools/build.sh` and `tools/check.sh` do this for you.

## Drive the real programs

`tools/e2e.sh`, `tools/fleet-run.sh` and `tools/prove-*.sh` build the real programs, start them and check them from outside. Besides the normal build dependencies, `prove-wayland.sh` needs Docker and the others need jq. Those that open a window also need Xvfb, xdotool and ImageMagick, `prove-voice.sh` needs FFmpeg, and `prove-window.sh` and `fleet-run.sh` need the `sqlite3` command. They take screenshots at fixed times, so run one at a time on a quiet machine.

The parts that are too long for shell are in [tools/proof](../tools/proof), which the scripts build first. Every place they click has a name in [positions.blood](../tools/proof/positions.blood). When a button moves, change it there.

## Test screen sharing without a desktop

To test just the floating window, build `blood build hearth_demo.main --dev -o bin/hearth-demo` after preparing audio libraries. The test needs Xvfb (`Xvfb` and `xvfb-run`), `xauth`, `openbox`, `xdotool`, `xprop` and `xmessage` (both in `x11-utils` on Ubuntu), ImageMagick (`import`, `convert`, `compare`) and `timeout`.

Run `timeout 40 tools/test-share-panel.sh bin/hearth-demo`. The `share-panel` demo supplies a local frame and an active call without using hardware or a server. The test checks focus, movement, stacking above another app, both actions and dismissal. It prints the directory containing the screenshots and logs.

Run `tools/prove-screens.sh` on Linux with Xvfb, xdotool, ImageMagick, jq, FFmpeg (including ffplay, libx264 and drawtext), DejaVu fonts and the normal desktop build dependencies. The script prints a temporary directory containing the recording `screens.mp4`, screenshots, logs and raw audio. Keep the test accounts and server data in that directory private.

The proof first checks that closing a selected X11 window and reusing its ID cannot redirect a share. Three release clients then join a local server on separate X displays. Two share different windows with changing colours and clocks. The proof checks the third display before confirmation, checks that both pictures change, and measures the two microphone tones in the third client's speaker output during that interval. It then checks stopping one share while still speaking, and leaving the call with the other share active. The MP4 is silent. `tools/prove-voice.sh` separately exercises packet loss, reordering and address changes.

Run `tools/prove-screens.sh --four` to test the limit. A fifth client joins after four presenters start. The test checks all four moving pictures and microphone tones, tries to start a fifth share, then checks that the new caller can take a slot when a presenter stops. This mode saves screenshots without recording a video.

Run `tools/prove-wayland.sh` for Wayland. It needs Docker and builds an Ubuntu 26.04 image, so nothing is installed on the machine. Inside, Hearth uses the real portal, PipeWire and a Sway desktop without a GPU. The test checks colours in all eight monitor orientations, a still and a moving screen, a refused choice, stopping while the choice is pending, an unplugged monitor, a stream that never starts and a crashed portal. The portal version in the image crashes when a monitor changes resolution, so resizing is not covered. Then one desktop app shares its screen and a second one watches it.

## Test cameras without hardware

Run `tools/prove-cameras.sh` on Linux with the same tools as the screen proof. It builds clients with `tools/build-gui.sh --test-camera`, which swaps in a synthetic camera backend for that test build only; normal development and release builds never read `HEARTH_CAMERA_TEST` and cannot reach the synthetic device. The proof sets `HEARTH_CAMERA_TEST=1` and `=2` on separate clients and checks the preview before confirmation, cancelling the preview, live camera and screen together, that an open picker closes and releases the camera once four videos are active, turning the camera off, leaving the call and quitting. It also checks that the camera marker descriptor is released after each case. Unit tests cover a refusal by the server, automatic media reconnect, joining another call and device release with the same synthetic backend. Real V4L2 and Media Foundation devices are not exercised by the proof.

Run `tools/test-native-camera.sh` after changing `pkg/call/native_camera.c`. It runs the Linux capture code against a fake driver under the address and undefined behaviour sanitizers: odd sizes and strides, a busy or unplugged device, damaged frames and refused requests.

## Share the machine

- Work in your own git worktree, and keep scratch files in your own folder under `/tmp/opencode`.
- Run one build or test at a time, with a time limit and a target: `timeout 300 blood test pkg/NAME`. Save `tools/check.sh` for the end.
- Leave the machine as it is: no `sudo`, firewall or network rules, system packages or services. If a test needs one of those, build the behaviour into the test program, for example a proxy the client connects to, or report it as not proven.
- Blood shares 16 job slots between all its processes (`/tmp/blood-jobserver-<uid>`). A build that starts while others hold them runs one C compiler at a time, so a cold window build takes 108 s instead of 25 s with the same processor time. Set `BLOOD_JOBSERVER=off` only to measure build times.

## Look up Blood instead of guessing

Load the `blood` skill with its `references/language.md` and `references/traps.md`. [docs/research](research) has the experiments behind Hearth's design.

## Rules the coding standards leave out

- Remove dead code, speculative options and TODOs.
- Keep one statement per line and blank lines between functions. Never pack code to lower a line count.
- Test crypto and codecs against published vectors, and name the source in the test title.
- Keep `workspace.blood`, `package.lock` and the contracts in `pkg/wire` and `pkg/store` unchanged unless your task calls for it. Report a contract that blocks you.

## Desktop updates

Desktop release builds prefill `wss://hearth-chat-6rdk9.fly.dev/gateway` on first sign-in. The address is editable. Development builds and update fixtures keep the localhost default.

`tools/build.sh --release`, `tools/package-linux.sh` and `tools/windows/package.sh` use `tools/build-gui.sh` for the desktop app. On a stable `vMAJOR.MINOR.PATCH` tag it embeds the version in an isolated build directory. `HEARTH_VERSION` supplies the tag for source archives and CI. Development builds, unversioned builds, prerelease builds and direct `blood build hearth.main` builds have updates disabled.

```sh
HEARTH_AUTO_UPDATE=0 tools/package-linux.sh
HEARTH_AUTO_UPDATE=1 HEARTH_VERSION=v1.2.3 tools/build.sh --release
```

`0` disables the updater even on a release tag. `1` requires a stable version. These are build settings; the server and CLI never self-update.

### Test offline

Once the toolchain and dependencies are installed (`blood pkg fetch` and `tools/audio-libs.sh linux`), no release, credentials, chat server or internet connection is needed:

```sh
blood test apps/hearth/update*_tests.blood
tools/test-update.sh
tools/test-update.sh --manual
```

The Linux test needs Xvfb, xauth and xdotool. It runs a temporary copy of Hearth with isolated settings, serves GitHub-shaped responses on loopback, clicks the down arrow, sends a damaged file, retries with a good file and verifies that the new executable starts with the same arguments. The replacement is the fixture executable with a marker appended so the test can check its exact bytes.

![Community bar during the automated test: update available, downloading, and retry after a failed verification](images/update.png)

`--manual` opens the window on your desktop. Click the down arrow once. The server pauses for two seconds so you can see the spinner. After the restart, check that the arrow is gone. Press Enter in the terminal to close the test copy. Both modes clean up the temporary files.

Only `--test-update` builds read `HEARTH_FIXTURE_PORT` and allow HTTP to the local fixture. Keep those executables out of release packages. [Windows instructions](WINDOWS.md#test-updates-offline) use the same fixture.
