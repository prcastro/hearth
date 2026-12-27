# 43 pkg/syntax highlighting

## Recommendation
Use `pkg/syntax` as-is for v1 fenced-code highlighting in chat; do not write a lexer and do not pull `pkg/tree_sitter` (use that only when folding or structural navigation is needed). It is pure Blood, `caps: []`, 12 languages + plain + Generic, carries a 64-byte Copy `Lexer`, allocates zero heap for the scanner/`next`, and returns `Tone` spans that map cleanly to UI text runs. Cache spans per line; keep one `Lexer` per fenced code block.

## API and language facts (source and spike verified)
- `pkg/syntax/README.md:3` lists 13 languages: Blood, Rust, Swift, Kotlin, TypeScript/JS (JSX/TSX), Python, Shell, JSON, C, SQL, YAML/TOML, Diff, plain; plus opt-in Generic. `Lang` has 14 variants including Plain and Generic (`syntax.blood:47-64`); `Tone` has 17 classes (`syntax.blood:10-29`).
- `lang_from_name(str) -> Lang` trims, ignores case, resolves aliases (ts/js/tsx/jsx/mts/cts/mjs/cjs, py/py3/python3, sh/bash/zsh/ksh/fish, yml/yaml/toml, sql/postgres/sqlite, jsonc/json5, patch/udiff, cpp/hpp/objc, etc.); unknown names and empty input return `Lang.Plain` (`syntax.blood:1017-1035`). `jsonc`/`json5` deliberately select strict JSON with no comments.
- `start(str) -> Lexer` enables JSX only for `jsx`/`tsx` (`syntax.blood:2857`); `Lexer.reset(mut lexer)` clears cross-line state while keeping language and JSX mode (`:2870`); `Lexer.state() -> State` is a summary, NOT a checkpoint: copy the whole 64-byte Copy `Lexer` to snapshot (`:310-317`, `:455`; size assertion `syntax_tests.blood:1152`).
- `lex_line(mut lexer, line: str, mut out: Vec<Span>)` clears `out` then emits `Span { start, end, tone }` in half-open byte offsets (`syntax.blood:3730`). `next(mut lexer, line, start_at) -> Run { end, tone }` is the incremental form; the caller tracks the start cursor (`:3168`). Docs recommend `lex_line` for single-pass O(n) lexing without per-call fingerprinting.
- Spans tile the entire line contiguously, including whitespace as `Tone.Space`, and always land on UTF-8 boundaries (verified in spike; `syntax_tests.blood:1607`). Cross-line constructs: C block comments, JS/TS templates/nested interpolation/regex/JSX, Python triple quotes, Shell substitutions/heredocs, Diff hunk counts. There is no Markdown parsing.
- Blood source itself lexes only `//` comments: `/* */` in `Lang.Blood` becomes Operator/Variable (spike output; expected, because Blood refuses block comments).

## Turning tokens into colored runs
Call `lex_line` per line, then for each `Span` take `line[sp.start..sp.end]` and emit a styled run from `sp.tone` (keyword bold/magenta, string green, comment gray, number yellow, type/function cyan/blue, addition/deletion diff colors; `Space` unstyled). The spike below does exactly this with `std.bytes.Bytes` and ANSI as the demo sink; a real UI maps `Tone` to theme colors/weights instead of ANSI. Merge adjacent runs with the same style if the UI wants fewer runs. Pre-reserve `out` (measured average 14 spans/line) so `lex_line` never grows it. Recoloring on theme change reuses cached spans; no re-lex needed. Keep one `Lexer` per code block and snapshot the 64-byte value at line starts if an incremental edit must re-lex from a checkpoint. Feed the fence info string through `lang_from_name`.

## Spike: exact working code
`package.blood` (no grants needed; locked `syntax` to tag v0.0.25, commit `427981f4d5a53da52eaa1f70b75170bd23c2de46`):
```blood
Package {
    name: "app"
    entry: "app.main"
    caps: [.Stdio]
    deps: [Dep { name: "syntax", source: .Blood }]
}
```
`app.blood`:
```blood
namespace app

priv fn sgr(t: syntax.Tone) -> str {
    if t == .Keyword { return "1;35" }
    if t == .StringLit { return "32" }
    if t == .Comment { return "90" }
    if t == .Number { return "33" }
    if t == .Type { return "36" }
    if t == .Function { return "1;34" }
    if t == .Addition { return "32" }
    if t == .Deletion { return "31" }
    if t == .Info { return "1;34" }
    "0"
}

pub fn main() -> u8 needs { std.sys.Stdio } fails { std.sys.IoError } {
    let demo: Vec<str> = [
        "pub fn add(a: u64, b: u64) -> u64 {",
        "    let total: u64 = a + b // sum",
        "    let s: str = \"total = $${total}\"",
        "    total",
        "}",
    ]
    let lx: syntax.Lexer = syntax.start("blood")
    let spans: Vec<syntax.Span> = Vec.with_capacity(64)
    let buf: std.bytes.Bytes = std.bytes.Bytes.new()
    for line in demo {
        syntax.lex_line(mut lx, line, mut spans)
        for sp in spans.view_of() {
            buf.push_str("\x1b[")
            buf.push_str(sgr(sp.tone))
            buf.push_str("m")
            buf.push_str(line[sp.start..sp.end])
        }
        buf.push_str("\x1b[0m\n")
    }
    std.sys.Stdio.write_out(buf.view_of())?

    let c: syntax.Lexer = syntax.start("c")
    let cs: Vec<syntax.Span> = Vec.with_capacity(32)
    syntax.lex_line(mut c, "/* open", mut cs)
    syntax.lex_line(mut c, "still */", mut cs)
    let js: syntax.Lexer = syntax.start("js")
    let jss: Vec<syntax.Span> = Vec.with_capacity(32)
    syntax.lex_line(mut js, "const s = `a $${x} b", mut jss)
    syntax.lex_line(mut js, "more`", mut jss)
    let cok: bool = cs.len() == 1 && cs[0].tone == .Comment
    let jok: bool = jss.len() == 1 && jss[0].tone == .StringLit

    let bench: Vec<str> = [
        "pub fn parse(input: str, count: u64) -> Result<u64, Error> {",
        "    let total: u64 = count * 0xFF + 10 // note",
        "    let name: str = \"value = $${total}\"",
        "    for i in 0..count { total += i }",
        "    total",
        "}",
    ]
    let rounds: u64 = 30000
    let bl: syntax.Lexer = syntax.start("blood")
    let bs: Vec<syntax.Span> = Vec.with_capacity(64)
    let t0: u64 = std.perf.now_ns()
    let emitted: u64 = 0
    for i in 0..rounds {
        for line in bench.view_of() {
            syntax.lex_line(mut bl, line, mut bs)
            emitted += bs.len()
        }
    }
    let t1: u64 = std.perf.now_ns()
    let lines: u64 = rounds * bench.len()
    std.sys.Stdio.write_out("c=$cok js=$jok lines=${lines} spans=${emitted} ms=${(t1 - t0) / 1000000u64} ns_line=${(t1 - t0) / lines}\n")?
    0
}
```
Test file (`app_tests.blood`) adds a `@budget(max_heap_allocs: 0)` wrapper around `lex_line` with `Vec.with_capacity(64)`; `blood test` reports `executed=2 passed=2`; `blood check` ok; `blood lint` 0 findings.

## Measured (Linux arm64, shared 16-core host, release unless noted)
- Release binary: **266,088 bytes** (ELF aarch64 PIE, dynamically linked libc, already stripped; `strip -s` gives 266,080 B). Dev binary: 724,472 B. Hello-world release without `syntax`: 85,504 B.
- Build: cold 0.91 s (first build after edit, dependency already in compiler cache), warm 0.04 s, dev 0.63 s; an earlier cold build that also compiled fetched `pkg/syntax` took 1.06 s. Timing is noisy on the shared host; treat as orders of magnitude, not benchmarks.
- Runtime: 180,000 lines / 2,520,000 spans, 190 B/line: release 66-123 ms => 0.37-0.68 us/line, 278-518 MB/s; dev build 476 ms (2.64 us/line). Earlier run of a larger program: `next()` 346 ns/line vs `lex_line` 308 ns/line.

## Risks
- It is a heuristic line lexer, not a parser: exotic regex/JS/TS/Shell constructs can be mis-toned; WebScript lookahead is capped at 1024 bytes (`SYNTAX_REGEX_NEXT_CAP`, `syntax.blood:68`) and long-line or nested-state overflow is handled conservatively. Do not use it for semantic highlighting.
- Blood samples must not use `/* */` (printed as operators/variables); `jsonc`/`json5` show no comments. Fenced-block parsing and language mapping are ours.
- `lex_line` allocates if `out` capacity is too small; there is no span merging, line-length limit, or per-block time cap. Bound block size/line count before lexing untrusted messages.
- Incremental `next()` snapshots need the whole `Lexer`; reconstructing from `State` alone breaks cross-line behavior. Non-contiguous `next()` calls after skipping bytes can invalidate cached context.
