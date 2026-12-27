# 45 — pkg/ui rich text (SPIKE)

## Recommendation
For Hearth v1, render rich messages with composed `View` leaves, not a rich-text widget: build each paragraph in `draw` by measuring words with `v.measure_text`, greedily wrap into lines at `max_w`, and emit one `v.row_ix(..., align: .Baseline)` per line containing `v.text` leaves with a per-run `ui.Style` (color + `ui.Font` face). Bold = `FACE_BOLD`, inline code = `FACE_MONO` + bg/pad/radius, links = colored text leaf + `v.on_click(msg)`, code blocks = one multiline `FACE_MONO` text node, tables = `v.grid` with `GridTrack`s. This shapes text exactly through the host (no overlap, no ellipsis), keeps real accessibility labels, and links were click-tested. Do NOT adopt `ui.tokens.layout_rich` + `View.paint_text` for v1: the kernel is a good pure layout layer but has no View measurer adapter, no hit-test/selection, no a11y, and `paint_text` runs ellipsize if its rect is under-measured. Keep it as the later path for single-node timelines/selection, after adding an exact `View.measure_text`-backed `RichMeasurer`.

## Working spike
Exact `package.blood` (tested in a local workspace copying `pkg/ui`, `pkg/ui/app`, `pkg/ui/tokens`, `pkg/abi`, `pkg/color`, `pkg/gpu`, `pkg/motion`, `pkg/verify`; native build with `BLOOD_CC=.../hearth/tools/cc`):

```blood
Package {
    name: "richdemo"
    caps: []
    test_caps: [.Env, .Stdio]
    deps: [
        Dep { name: "ui", allow_ffi: true },
        Dep { name: "ui.tokens" },
        Dep { name: "ui.app", allow_ffi: true },
    ]
    batches: [
        Batch { name: "richdemo", marks: [.Leaf], include: ["pkg/richdemo/*.blood"], exclude: ["pkg/richdemo/*_tests.blood"] }
        Batch { name: "tests", marks: [.Test, .Leaf], include: ["pkg/richdemo/*_tests.blood"] }
    ]
}
```

Exact core of the working renderer (`richdemo.blood`, 182 lines, 0 comments):

```blood
pub fn font_for(kind: u8) -> ui.Font {
    match kind {
        K_BOLD => ui.Font.sized(14.0, ui.FACE_BOLD)
        K_CODE => ui.Font.sized(12.5, ui.FACE_MONO)
        K_MUTED => ui.Font.sized(12.0, ui.FACE_REGULAR)
        _ => ui.Font.sized(14.0, ui.FACE_REGULAR)
    }
}

pub fn style_for(kind: u8, t: ui.Theme) -> ui.Style {
    let base = ui.Style { font: font_for(kind), color: .Some(color_for(kind, t)) }
    if kind == K_CODE {
        ui.Style { bg: .Some(code_bg()), radius: 3.0, pad: ui.Insets.xy(3.5, 1.0), ..base }
    } else if kind == K_LINK {
        ui.Style { hover_color: .Some(ui.Color.srgb(160u8, 205u8, 255u8, 1.0)), ..base }
    } else { base }
}

pub fn flow(mut v: ui.View<Msg>, key: str, pieces: Vec<Piece>, max_w: f32, t: ui.Theme) {
    v.col(key, ui.Box { gap: 3.0, h: .Hug }) { mut v =>
        let line: Vec<Piece> = []
        let line_ix: u64 = 0u64
        let line_w: f32 = 0.0
        let space_w: f32 = v.measure_text(" ", font_for(K_PLAIN))
        let pending_space = false
        for p in pieces {
            if p.text == " " { if line.len() > 0u64 { pending_space = true }; continue }
            let word_w: f32 = v.measure_text(p.text, font_for(p.kind))
            let extra: f32 = if pending_space { space_w } else { 0.0 }
            if line.len() > 0u64 && line_w + extra + word_w > max_w {
                v.row_ix(line_ix, ui.Box { h: .Hug, gap: 0.0, align: .Baseline }) { mut v =>
                    for j in 0..line.len() { emit_piece(mut v, j, line[j].clone(), t) }
                }
                line.clear(); line_ix += 1u64; line_w = 0.0; pending_space = false
            }
            if pending_space { line.push(sp()); line_w += space_w; pending_space = false }
            line.push(p.clone()); line_w += word_w
        }
        if line.len() > 0u64 {
            v.row_ix(line_ix, ui.Box { h: .Hug, gap: 0.0, align: .Baseline }) { mut v =>
                for j in 0..line.len() { emit_piece(mut v, j, line[j].clone(), t) }
            }
        }
    }
}

priv fn emit_piece(mut v: ui.View<Msg>, ix: u64, piece: Piece, t: ui.Theme) {
    let st = v.style(style_for(piece.kind, t))
    v.text("t${ix}", piece.text, st)
    if piece.kind == K_LINK { v.on_click(Msg.OpenLink) }
}
```

The `paint_text` bridge tested in isolation (works but under-measured rects ellipsized in a PNG attempt):

```blood
v.stack("rich", ui.Box { style: box_st, w: .Fill, h: .Fixed { pt: h_pt } }) { mut v =>
    let _ = v.paint_rect(ui.PaintRect { at: ui.Rect.new(x - 2.0, y, w + 4.0, 20.0), fill: code_bg(), radius: 3.0 })
    let _ = v.paint_text(d.text[a..e].clone(), ui.PaintText {
        at: ui.Rect.new(x, y, w, 20.0), color: ink, font: ui.Font.sized(14.0, face)
    })
}
```

Artifacts: `/tmp/opencode/hearth-r/45/ws/pkg/richdemo/{package.blood,richdemo.blood,richdemo_tests.blood,richdemo_tests}` (tests file 207 lines), PNG `/tmp/opencode/hearth-r/45/out3.png` (1520x1240 @2x for 760x620 pt; visually checked: mixed bold/plain/mono/link paragraph wraps in 2 lines, inline code pill, code block, grid table, link click state). Tests use `ui.Scene.open` + `ui.FakeShell` + `ui.OutlineText` + `step_outline_with`; 4 tests pass: baseline row spacing and link click, wrapped flow rows (>=3 rows at `max_w=200`, no row 12), `layout_rich` across 4 styles + atom (`lines>=2`), `paint_text`/`paint_rect` acceptance plus `v.node_count()==1` before a child and rejection after a child.

Measured on this machine: `blood check pkg/richdemo/` ok; `blood test pkg/richdemo/` 4 passed, 4.4 s wall; `blood build richdemo.main` cold 10.3 s, warm ~6.0 s (one shared-host run 23.7 s), binary 1,250,800 bytes, `strip` no change; `./richdemo --headless-render out3.png --frames 16` ~0.27 s, prints `saved PNG: out3.png (ok)`, last frame 2 quads / 52 text runs.

## Evidence (source file:line)
- Single-style text leaves only: `View.text/label/text_box/item` (`pkg/ui/view.blood:1477-1511`). Style owns one `font` + one `color` (`pkg/ui/slab/slab.blood:357-474`); `Font` (`slab/slab.blood:830-844`) has scale/size/face/align/line_height/tabular/letter_spacing, no italic/underline/strike. Built-in faces: `FACE_REGULAR, MEDIUM, SEMIBOLD, BOLD, MONO, LIGHT, TABULAR_MONO, USER` (`pkg/ui/gpu/abi.blood:565-572`). No inline-run, span, link, selection or table View call exists.
- Text leaves are accessibility `Role.Label` (`pkg/ui/a11y.blood:327`); `View.text` wraps itself at container width (tested height grows; `slab/layout.blood:640-690`).
- Links: none built in; `v.on_click` attaches by pointer/keyboard (`view.blood:1578`); tested click hit on a text leaf and set state.
- Tables: build from `View.grid` (`view.blood:867`) with `GridTrack.Fixed/Fr/Auto` (`slab/slab.blood:49-53`); baseline rows use `Align.Baseline` (`slab/slab.blood:28`); many rows = many `grid`s or cells.
- Selection/copy: only fields/editors (`View.field` `view.blood:2607`, `View.text_field` `view.blood:2510`, `View.editor` `pkg/ui/editor.blood:80`) with `FieldSelection`; static text has no selection/caret/hit-test API.
- Rich kernel: `ui.tokens.TextStyle` flags ITALIC/UNDERLINE/STRIKETHROUGH (`pkg/ui/tokens/rich_text.blood:11-15`), `RichDoc` (`:144`), `RichText` spans/atoms, `PositionedRun` (`:154`), `RichMeasurer` trait (`:211-214`), `layout_rich` (`:1521`); wrap modes/ellipsis/bidi/zero-alloc warm tests (`tokens/rich_text_tests.blood:638`). No production caller in `pkg/ui`; no renderer/hit-test/selection glue.
- Positioned painting: `View.paint_text` (`pkg/ui/gpu/paint_text.blood:199`, `PaintText` `:10`) and `View.paint_rect` (`pkg/ui/gpu/paint_rect.blood:125`) emit into `FrameBuffers` without retained nodes/a11y and must be called before children of the open group (`paint_text.blood:1-3`); Linux single-line runs are ellipsized when wider than their rect (`pkg/ui/linux/text_linux.c:4,589`) — confirmed visually with an approximate measurer ("Rich…", "one stack no…"). `Scene.reserve_paint_text`/`reserve_paint` exist for capacity (`paint_text.blood:250`, `paint_rect.blood:140`).

## Risks
- Node count: one leaf per word/space piece (52 runs for the sample); 100-word messages cost ~100–200 retained nodes, so long timelines need either `col_rev`/virtual list budgeting or the future single-stack `RichLayout` path.
- `View.measure_text` is cached host measurement with a deterministic fallback on the first uncached/hostless pass (`view.blood:358-389`); `ui.app.run` retries draw, direct tests see fallback widths. Do not gate control existence on an uncached measurement; pre-measure chat strings.
- No italic/underline/strikethrough on `ui.Style`: links need color/underline via sibling rect or `paint_rect`; italic needs a registered `FACE_USER` font path (UNVERIFIED on Linux headless). Long unbreakable words overflow the flow line. No bidi/wrap rules in `flow` (kernel has bidi, unused). No message text selection/copy; add a copy button or later selection model.
- `paint_text` path needs an exact measurer (trait has no host access; a two-pass `measure`/replay or View-owned adapter is UNVERIFIED) and a11y labels for painted text; without it links are not clickable per run.
- UI depends on native C/wgpu/FreeType libs and adds ~1.25 MB binary and ~6–10 s build; not suitable for the server binary.
