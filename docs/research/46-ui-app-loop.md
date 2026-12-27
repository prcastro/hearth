# 46 — pkg/ui app loop with background work (SPIKE)

## Recommendation
Use `ui.app.Runner` for multi-window/native Hearth: background network work writes to a `std.os.unix_pair_nonblocking` socketpair (or pipe), the UI thread declares `sh.fd(read_raw, Msg.FdReady)` in the shell callback, and wakes only when the kernel reports readability; drain the fd (and optionally a `Channel`) after `Runner.next` returns. Use `sh.every("tick", ...)` for periodic UI updates and `sh.at("deadline", ...)` for one-shots. For the composer, do NOT use `v.editor`/`SharedDocument` externally in v0.0.25: its document is `priv` with no public text accessor and no Scene-to-document typing path; build a multiline composer on a focusable `v.col` + `v.on_input` (handle `InputKind.Text`, `KeyIn.Enter`/`Space`/`Backspace`), focus with `Cmds.focus`, and shortcuts with `v.key`. For a chat timeline use `v.list` + `ui.VList` with fixed-height rows matching `VList.push` estimates and `scroll_to(std.i64.MAX)` to follow the bottom; clear `Shell.fd` on EOF or the dead fd wakes every turn.

## Working spike (exact)
Tested in `/tmp/opencode/hearth-r/46/spike` (full source `app/main.blood`, `app/main_tests.blood`; local workspace copies of `pkg/{ui,abi,color,gpu,motion,verify}` and selected `pkg/ui/*` subpackages). Build: `BLOOD_CC=/home/ubuntu/dev/hearth/tools/cc`.

`workspace.blood` (no grants; caps omitted = all):
```blood
Workspace {
    members: ["app", "pkg/ui", "pkg/ui/app", "pkg/ui/inbox", "pkg/ui/authority", "pkg/ui/doc", "pkg/ui/handoff", "pkg/ui/render_plan", "pkg/ui/tokens", "pkg/abi", "pkg/color", "pkg/gpu", "pkg/motion", "pkg/verify"]
}
```
`app/package.blood` (exact):
```blood
Package {
    name: "app"
    entry: "app.main"
    ffi: Ffi {}
    deps: [
        Dep { name: "ui", allow_ffi: true }
        Dep { name: "ui.app", allow_ffi: true }
    ]
}
```
Excerpts from the tested `app/main.blood` (source has no comments; setup lines elided):
```blood
pub fn shell(s: App, mut sh: ui.app.Shell<ui.app.Main, Msg>) {
    sh.window(ui.app.MAIN, "Hearth spike", 620.0, 440.0)
    sh.every("tick", std.time.millis(20), Msg.Tick)
    sh.at("deadline", s.deadline_ns, Msg.Deadline)
    if s.fd_raw >= 0i32 { sh.fd(s.fd_raw, Msg.FdReady) }
}

pub fn apply_input(move e: ui.InputEvent) -> ui.Reply<Msg> {
    let ctrl = e.mods.cmd
    match move e.kind {
        ui.InputKind.Down { .. } => .Take,
        ui.InputKind.Text { text } => .Send(Msg.InsertText { text: move text }),
        ui.InputKind.Key { key, .. } => match key {
            ui.KeyIn.Enter => if ctrl { .Send(Msg.Send) } else { .Send(Msg.Newline) },
            ui.KeyIn.Space => .Send(Msg.Space),
            ui.KeyIn.Backspace => .Send(Msg.Backspace),
            _ => .Pass,
        },
        _ => .Pass,
    }
}

pub fn App.push_line(mut s: App, move msg: str) {
    let units = row_units_for(msg)
    let pt = units.to_f32() / 64.0
    if !s.list.push(pt, false) { return }
    s.msgs.push(move msg)
    s.total_units += units
    if s.follow { let _ = s.list.scroll_to(std.i64.MAX) }
}

let at = s.list.shown()
v.list("rows", ui.Box { style: list_st, h: .Fixed { pt: LIST_VIEW_PT }, w: .Fill }, at, |mut v| {
    for r in at.first..at.end {
        let h = row_units_for(s.msgs[r]).to_f32() / 64.0
        v.row_at("row", r, ui.Box { h: .Fixed { pt: h }, w: .Fill }, |mut v| {
            v.text("body", s.msgs[r], ui.StyleId.none())
        })
    }
})
v.col("composer", ui.Box { style: comp_st, h: .Fixed { pt: 96.0 }, w: .Fill }, |mut v| {
    v.text("draft", hint, ui.StyleId.none())
})
v.on_input(|move e| apply_input(move e))
v.key(.Char { ch: 107u32 }, ui.Mods { cmd: true }, Msg.FocusComposer)
```
`on` maps `FocusComposer => cmds.focus(ui.key("root").child("composer"))`, `Send => s.submit()`, `FdReady` sets a flag and `run_session` calls `drain_fd(s.fd_raw)` after each `r.next`, pushes lines into `s.rx`, sets `s.fd_raw = -1` on EOF, and drains `s.rx` by newline; `produce(wr_raw, 5, 60)` runs in `scope { let t = fork { produce(...) } ... Task.join(t) }`, sleeps 60 ms, sends `"server: pushed message N\n"` via `std.os.send_all`, then closes its fd. `main` provides `ui.WindowHost, std.os.Libc, std.tasks.PoolTasks`; `Ffi {}` is required to provide `std.os.Libc`.

## Measured
- `blood test app`: 3/3 pass (list bottom/anchor, headless Scene focus+typing+paging, headless Runner socket wake + timers).
- `blood run app.main -- --headless --seconds 1 --tick-ms 0`: opened=true, ticks=0, fd_hits=5, net_count=5, rows=35 (5 background messages woke an idle UI, then `at` deadline exited).
- `blood run app.main -- --headless --seconds 2`: opened=true, ticks=94, net_count=5, deadline_hit=true.
- Release build (`blood build app.main`): cold 8.48 s, warm 4.59 s (shared host), stripped ARM64 ELF **1,578,480 bytes** (1.6M); linker warning `-z pack-relative-relocs ignored`; `dbg` is stripped in release so print with `std.os.print`.
- Real X11 under `Xvfb :146 -screen 0 1024x768x24`: window found (`xdotool search`: id 2097152, geometry 620x440), `opened=true`; `xdotool windowfocus`, `key ctrl+k`, `type "hello x11"`, `key Return`, `type "second line"`, `key ctrl+Return` produced `sent=1`, `sent0=hello x11\nsecond line`, `rows=36`, composer cleared; screenshots via `import -display :146 -window root` (PNG 1024x768) show list at bottom and message rendered. Live no-tick run (`--seconds 2 --tick-ms 0`): opened=true, ticks=0, fd_hits=5, net_count=5, deadline_hit=true — fd wake alone woke the X11 loop.
- Headless note: plain `Space` arrives as `Key { key: .Space }`, not `Text`; initial X11 test dropped spaces until handled. `std.os.args()` starts at the first user arg (no argv[0]); `dbg` in `blood run` works, release strips it.

## Evidence (Blood source)
- `Shell.fd/every/at/window`: `pkg/ui/app/sinks.blood:143,172,214,234,254`; clear-per-turn at 66; wake hint only `Shell.frame` at 269.
- Runner open/open_headless/next/send: `pkg/ui/app/runner.blood:428,433,2680,2651`; callback contract shell->draw->on->poll; `next` needs `Shell` impls.
- FD wake: `Runner.reconcile_wakes` watches `fd` via `sh.watch_fd(decl.fd, FD_WAKE_EVENT_KIND)` at `runner.blood:1203,1217`; rearm/remove at 1136; wait cap/degraded constants `app/spec.blood:177-191,184,188`; `Window.watch_fd/rearm/drop` `window/shell.blood:239-271`; Linux watch impl `linux/shell_linux.c:943` (dups fd CLOEXEC, returns 0 for scripted headless; X11 live uses it; EOF/level readiness stays readable, so undeclare on close).
- `ui.inbox` is NOT a wake channel: generational ticket table for async host completions, pure-Blood, no OS/fd/threads (`pkg/ui/inbox/README.md:3-12`, `inbox.blood:113,158`).
- Virtual list: `ui.VList` `pkg/ui/slab/fenwick.blood:229`; `ListAt` 221; `scroll_to` clamps with private `max_offset` 259/265; `shown` 328; `measured` 337 has no non-test caller — external apps cannot call it (no public Scene slab access) so fixed-height rows matched to `push` are the reliable v1 pattern. `v.list`/`View.open_list` `view.blood:742,875`; row ID `id_at` `view.blood:519`.
- Focus/shortcuts: `View.on_input` `view.blood:1761` (`Reply` 1679, `InputKind` 1691, Space comment 1712); `View.key` 2997; `Cmds.focus` `app.blood:103`; `Scene.focused/rect_of/input_with/step_with` `step.blood:447,411,4515,1114`; `FakeShell` `inspect/tape.blood:123`; key routing docs `README.md:259-263`.
- Editor limitation: `SharedDocument` has `priv doc` (`editor.blood:9-10`), public API only `new/pane_live/mount/session/position` (16-61) plus `View.editor*` 80-114 and `Scene.edit_document` 176; external read `book.doc.text()` fails `sealed_field_read: doc is private`. `View.platform_field` multiline (view.blood:2462) is native-host-owned; single-line `v.field` strips newlines. Hence the own `v.on_input` composer.

## Risks / limits
- External `SharedDocument`/`v.editor` is incomplete as a chat composer in 0.0.25 (no public text read/clear/selection; no Scene input→document commit); plan either an upstream public accessor or keep the own composer.
- `VList` hides `max_offset`/viewport setter and `measured` is unreachable externally; resize/height changes require app-side estimates or rebuilding the list (or expose a helper upstream).
- `Runner` and `ui` require `Ffi {}`/`allow_ffi` and `std.os.Libc` for `unix_pair`; headless `watch_fd` behavior differs by build, and release builds strip `dbg`.
- EOF on a watched fd is level-readable: undeclare `Shell.fd` promptly or the UI spins every turn; `Window.watch_fd` holds a CLOEXEC dup, 256-watch global cap (`linux/shell_linux.c`).
- No window manager was run under Xvfb; window placement/focus and Wayland were not verified (UNVERIFIED); build times are noisy shared-host numbers.
