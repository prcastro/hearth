# 42 pkg/md: typed tree or HTML/ANSI only?

## Recommendation

**Reuse `pkg/md` as the server-side Markdown parser; it is not just an HTML/ANSI renderer.** It exposes a typed, streaming `Block`/`Inline` event API with byte spans, and `pkg/md` is pure Blood (`caps: []`). Use it behind a `RichText` port:
- Parse with `Flavor.Gfm` through `md.parse_events` (or `EventStream` for incremental input) and map events into Hearth's own owned AST/DTO (stored as structured data, never raw HTML). Events borrow `batch.text` only during the callback, so materialize/own what the store keeps.
- Do not use `Inline.Html` or `unsafe_html`; render `Html` events as escaped text. Check `safe` on `Link`/`Image`/`Autolink` and turn unsafe targets into plain label text (the parser emits `safe=false`, it does not remove them).
- Use `md.Inlines.parse_cell` + `md.split_table_row` for table cells (they unescape `\|`); use `Block.Code.info` as the fence language tag.
- Do **not** write our own CommonMark/GFM parser in v1: the dialect edge cases (delimiter runs, rule of three, entities, reference links, tables, GFM autolinks) are costly, and `pkg/md` has ~146 tests. Fork/own parser only if the ~530 KiB binary cost is unacceptable; keep the same AST boundary.

## Spike (verified on Blood 0.0.25)

`/tmp/opencode/hearth-r/42/minimal/package.blood` (via `blood pkg add md`; pulls `md`, `ansi`, `html`; no grants, `caps: []`):
```blood
Package {
    name: "minimal"
    version: "0.1.0"
    entry: "minimal.main"
    deps: [Dep { name: "md", source: .Blood }]
}
```

`/tmp/opencode/hearth-r/42/minimal/main.blood`:
```blood
namespace minimal

pub fn main() needs { std.sys.Stdio } fails { std.sys.IoError } {
    let src = "# Hi *there*\n\n- [x] a `b` ![i](j.png)\n\n| x | y |\n|:--|--:|\n| 1 | 2 |\n\n```rust\nfn main() {}\n```\n"
    let out = std.bytes.Bytes.new()
    md.parse_events(src, .Gfm, |batch, mut inlines| {
        for ev in batch.events {
            match ev {
                .Heading { text, .. } | .Para { text, .. } => {
                    out.push_str("text: ")
                    inlines.parse(text.slice(batch.text), |iev| {
                        match iev {
                            .Text { text: t } => out.push_bytes(t),
                            .Code { text: t } => { out.push_str("`"); out.push_bytes(t); out.push_str("`") }
                            .Image { dest, .. } => { out.push_str("img:"); out.push_bytes(dest) }
                            .Open { .. } => out.push_str("*"),
                            .Close { .. } => out.push_str("*"),
                            _ => ()
                        }
                    })
                    out.push_str("\n")
                }
                .Code { info, text } => { out.push_str("code: "); out.push_bytes(info.slice(batch.text)); out.push_str(": "); out.push_bytes(text.slice(batch.text)); out.push_str("\n") }
                .Table { layout, .. } => out.push_str("table cols=${layout.end - layout.start}\n"),
                .Item { task, .. } => {
                    let done = task is .Checked
                    out.push_str("item done=${done}\n")
                }
                _ => ()
            }
        }
    })
    std.sys.Stdio.write_out(out.view_of())?
}
```
Output: `text: Hi *there*` / `item done=true` / `text: a \`b\` img:j.pngi` (alt inline events follow `Image`) / `table cols=2` / `code: rust: fn main() {}`.

Measured (shared 16-core arm64 box, noisy):
- Build `--release`: first build 1.9–3.3 s (baseline hello package 1.4 s dev, 0.12 s cached); warm rebuild 0.03–0.04 s.
- Binary: parse-only minimal 615,432 B; full demo (`to_html`+`to_ansi`, `/tmp/opencode/hearth-r/42/mdspike`) 645,624 B; hello baseline 85,440 B. **md adds ~518 KiB**; ELF already stripped (`strip` changes 0 B).
- Source: `pkg/md` ~12k lines / 505 KB. Parse throughput on a 284-byte GFM doc x500 (includes callback inline parse): ~132 MB/s (`ns` ~1.07 ms total). Tests claim warmed `EventStream` does a second parse with zero heap allocations (`md_tests.blood:1461`).

## Evidence (Blood source `pkg/md`)

- **Typed events, not a DOM tree:** `Block` = `Quote/EndQuote/EndList/Item{kind,position,task}/EndItem/Heading{level,text}/Para{text,parent}/Rule/Code{info,text}/Raw/Table{text,layout}` (`scan.blood:25-39`). `Inline` = `Text/Code/Html/Autolink{kind,text,safe}/Open/Close{Em,Strong,Del}/Link{...}/EndLink/Image{...}/EndImage/Break{Soft,Hard}` (`inline.blood:40-55`). Event streaming: `EventStream.new/feed/finish` (`stream.blood:847-899`), one-shot `parse_events` (`stream.blood:913`); HTML/ANSI still available via `to_html_with`/`to_ansi` (`stream.blood:1023-1034`).
- **Spans:** every `Span` indexes `Batch.text` (normalized LF/stripped prefixes); `Batch.sources[i]` is the raw original byte range including markers and closing events are zero-length; `Batch.source_span` maps normalized spans back (`stream.blood:3-46`). Verified table `src=103..153`, item `190..200`, closing `EndItem`/`EndList` at zero-length spans.
- **Tables:** `Table{text,layout}`, `TableColumn{cell:Span,align}` with `Align.None/Left/Right/Center`, `layout.start/end/body` (`block.blood:89-100`); `split_table_row` (`block.blood:429`) splits body rows respecting code spans and `\|`; `Inlines.parse_cell` unescapes `\|` (`inline.blood:498`). Verified left/right header alignment and cells `a | b`, code `x`.
- **Code/images/links:** `Code.info` is raw undecoded fence info (`scan.blood:20-36`); `Inline.Image`/`Link` carry `dest`, optional `title`, `safe`; `Image` emits alt inlines until `EndImage`. Verified `L(true,https://example.com=t)`, `I(true,img.png) T(pic) /I`.
- **Safety is caller-owned in event mode:** parsing `Raw <b>html</b> [bad](javascript:alert(1)) www.example.org` emitted `H(<b>)`, `L(false,javascript:alert(1))`, `A(w,true,...)`. HTML/ANSI modes escape raw HTML, strip control/bidi bytes, and enforce URL allowlist unless `unsafe_html` (`README.md:33-39, 43-49`); options `plain/commonmark/gfm` (`md.blood:414-438`).
- **Limits:** link label <=999 Unicode scalars (`reference.blood:31`, `README.md:119`); bare link destination 32 paren levels; ANSI indent 32; ragged table synthetic cells <=`1024 + bytes_seen/8` (`block.blood:164-168`); footnotes unsupported; no parser nesting depth cap (explicit stacks), memory O(size of one giant block), deferred reference-definition buffering (bmd indexes/replays after 64 KiB) (`README.md:105-122`).
- **Ergonomics:** `md.Inlines` has private fields and no public constructor (`block.blood:107-114`); it is only obtained in the `parse_events`/`EventStream` callback. There is no API to parse an inline fragment standalone; wrap it in a paragraph or run a tiny `parse_events`. `Batch` cannot be copied/constructed (`stream.blood:12-27`).

## Risks

- **Borrowed events:** `Batch.text` and event slices die after the callback, and `Batch` spaces/offsets are normalized. Copy/own text or record offsets into stored source; do not keep slices.
- **XSS-equivalent injection:** `Inline.Html` and `safe=false` links are emitted raw; our renderer must whitelist node kinds and URL schemes. Do not pass `unsafe_html`.
- **Extension gap:** no GFM footnotes, mentions, spoilers, custom emoji, or underline; our AST needs its own mention/channel/emoji nodes (resolve from `Text` events) and may pre-process only where unambiguous.
- **Binary/compile cost:** ~518 KiB and first-build seconds for md; acceptable for now, but if binary size becomes strict, gate it to the message-edit/render path and watch for `ansi`/`html` deps inclusion.
- **Reference definitions & streaming:** forward reference definitions delay block delivery; if we parse incrementally per message, complete messages are the unit so this is bounded; avoid feeding unbounded channel history as one `EventStream`.
- **Unverified:** exact CommonMark conformance score against the 0.31.2 spec suite was not run; 146 internal test declarations exist but spec coverage/count was not measured.
