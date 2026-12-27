# 50 SPIKE: codecs for a gateway event enum

## Recommendation
Use `@derive(std.Json)` on the gateway event enum for v1 external/bot traffic, with `@std.Json(tag: "t")` (internally tagged `{"t":"Message","id":...}`) so unknown sibling keys are skipped and the wire stays bot-friendly. Keep a domain enum separate from wire DTOs so the codec can move behind a port later. Use `@derive(bind.Pack)` only for same-build internal frames (IPC, cache, disk) with an explicit magic and version header via `bind.expect_header`, never as the public gateway. Do not ship hand-rolled msgpack/CBOR in v1: no derive for enums, so every event costs a manual encoder/decoder (~110 lines each here), and our manual codecs were slower than JSON while saving only 19 of 79 bytes on the sample. If binary evolution is later required, use `pkg/proto` (field-tagged, unknown-field retention) or CBOR deterministic, not Pack or the manual map codecs.

## Evidence
- `@std.Json` derives a struct/enum codec: enum is `{"Variant":{..}}` or bare `"Variant"` by default, `@std.Json(tag:"t")` makes it internally tagged; attrs cover `rename`, `alias`, `rename_all`, `default`, `omit_empty`, `flatten`, `transparent`, `deny_unknown_fields`; unknown payload keys are skipped, unknown variant/missing required/duplicate recognized key/trailing data fail `std.json.Bad {at, field, expected, found}`; depth cap 128 (`std/json.blood:178-256,1144,1204`; `std/json/dom.blood:137`). Tested: external-tag enum rejects an unknown top-level key; tagged enum accepts `"extra":9`; missing non-default `Vec` fails.
- `bind.Pack`: fields are positional, enum variant is its zero-based declaration index as a varint tag; no field names, no version/schema envelope; `bind.reader` caps input at 16 MiB (`MAX_PACK_BYTES`), depth 200 and a work budget; failure is `std.Malformed {at}`; trailing bytes need `bind.finished`; `expect_header(magic, version)` is the documented envelope and docs recommend `pkg/proto` for evolvable binary formats (`std/bind/pack.blood:1-5,32,57,64,135`; `std/bind/pack_derive.blood:697-718`). Reordering/inserting fields or variants breaks old peers; unknown tag 9 failed in test.
- `pkg/msgpack`: pure Blood, `caps: []`, no FFI; typed `Writer`/`Reader` and DOM/framer, but "No `@derive(msgpack.*)` macro is included yet" (`pkg/msgpack/README.md`); defaults 64 MiB, depth 128, 1M elements, UTF-8 validation; error is `Error {at, fault}`; `Reader.skip_value` enables unknown-field skipping; `expect_end` checks trailing bytes (`pkg/msgpack/types.blood:210-235`; `reader.blood:1288`).
- `pkg/cbor`: pure Blood, `caps: []`; typed `Encoder`/`Decoder`, `Doc`/`Value`, no derive; `Options.standard()` limits 16 MiB, depth 64, 1M items, indefinite allowed; `Options.deterministic()` enforces canonical/sorted/unique maps; error is `Error {at, fault}`; unknown fields must be skipped manually with `Decoder.skip` (`pkg/cbor/types.blood:151-200,225-235`; `decoder.blood:1156`). Our msgpack/CBOR map codecs skipped unknown top-level `v` and payload `future` keys and rejected bad tags/truncation in tests.
- JSON encode/decode is direct generated code; msgpack/CBOR numbers are our straightforward map-with-names code (not library-optimal). Wire sizes for sample `Message{id:123456789,channel:42,text:"hello world",mentions:[7,9]}`: Pack 21 B, msgpack 60 B, CBOR 61 B, JSON 79 B.

## Measured (shared 16-core arm64, competitive load)
`blood bench --samples 20` then `--samples 40`: run 2 was ~2x slower on every codec from CPU contention; ratios held (e.g. Pack encode 13.6 -> 26.9 ns, JSON decode 51 -> 97 ns). Numbers below are run 1 / run 2 medians, ns per encode or decode of the sample event.
| codec | encode ns | decode ns | wire B | cold build s | warm no-op s | stripped B |
|---|---|---|---|---|---|---|
| Pack derive | 13.6 / 26.9 | 26.0 / 55.5 | 21 | 1.28 | 0.02 | 130392 |
| JSON derive | 48.1 / 94.3 | 51.0 / 97.3 | 79 | 2.45 | 0.06 | 202352 |
| msgpack manual | 26.5 / 50.3 | 89.4 / 184.1 | 60 | 1.42 | 0.03 | 143208 |
| CBOR manual | 28.1 / 51.7 | 153.2 / 279.6 | 61 | 2.12 | 0.03 | 193032 |

Cold = release build with fresh `--db` and `BLOOD_OBJ_CACHE=0`; warm = same db rebuilt unchanged (no-op cache hit); binary includes the `std.sys.Stdio` read/write main, so sizes are baseline-plus-codec, stripped with `strip -s`.

## Risks
- Blood is pre-alpha with no 1.0 back-compat; pin the compiler (0.0.25) and golden wire tests. Derived JSON names couple the wire to variant/field names; use `rename`/`alias` and additive `Option`/default fields for evolution.
- Benchmarks are noisy on this shared machine and cover one small event; measure quiet-machine, larger payloads, and allocation counts before capacity decisions (`std.perf.heap_allocs`/`heap_bytes` not measured here).
- Manual msgpack/CBOR timing/code size reflects our implementation only; DOM/Value/streaming APIs and `pkg/proto` were not benchmarked (UNVERIFIED).
- Pack positional layout is brittle without a version header; do not let bots or mixed server versions speak it.

## Exact working code (verified: `blood test` 1/1 passed)
`package.blood` (no `caps`/grants needed; both packages are `caps: []`):
```blood
Package {
    name: "mini"
    version: "0.1.0"
    deps: [Dep { name: "msgpack", source: .Blood }, Dep { name: "cbor", source: .Blood }]
}
```
`lib.blood`:
```blood
namespace mini

@derive(std.Json, std.Eq)
@std.Json(tag: "t")
pub enum Ev { Ready { id: u64 }, Ping }

@derive(bind.Pack, std.Eq)
pub enum PackEv { Ready { id: u64 }, Ping }

test "four codecs" {
    let a = Ev.Ready { id: 7u64 }
    let j = std.json.encode<Ev>(a)
    assert j == "{\"t\":\"Ready\",\"id\":7}"
    assert std.json.decode<Ev>(j)? == a
    let p = PackEv.Ready { id: 7u64 }
    let pb: buf<u8> = std.buf.new<u8>()
    bind.Pack.pack(p, mut pb)
    assert pb.len() == 2u64
    let pr = bind.reader(pb.view_of())?
    let pd: PackEv = bind.Pack.unpack(pb.view_of(), mut pr)?
    assert pd == p && pr.at == 2u64
    let w = msgpack.Writer.with_capacity(32u64)
    w.write_map_len(2u32)
    w.write_str("t")?
    w.write_str("Ready")?
    w.write_str("id")?
    w.write_uint64(7u64)
    let mw = w.finish()
    let r = msgpack.Reader.new(mw.view_of())?
    assert r.read_map_len()? == 2u32
    let k0: [u8] = r.read_str_bytes()?
    assert k0.len == 1u64
    assert r.read_str()? == "Ready"
    let _k1: [u8] = r.read_str_bytes()?
    assert r.read_uint64()? == 7u64
    r.expect_end()?
    let e = cbor.Encoder.with_capacity(32u64)
    e.map(2u64)
    e.text("t")
    e.text("Ready")
    e.text("id")
    e.u64(7u64)
    let cw = e.finish()
    assert cw.len() == 13u64
    let d = cbor.Decoder.standard(cw.view_of())?
    assert d.map(cw.view_of())?.unwrap_or(0u64) == 2u64
    assert d.text(cw.view_of())? == "t"
    assert d.text(cw.view_of())? == "Ready"
    assert d.text(cw.view_of())? == "id"
    assert d.u64(cw.view_of())? == 7u64
    d.expect_end()?
}
```
