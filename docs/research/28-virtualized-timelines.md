# 28 Virtualized chat timelines

## Recommendation

- Normal top-to-bottom item order in a plain scroll container. Do NOT use `column-reverse`, `scaleY(-1)` or a bottom-up coordinate system: TanStack now rejects them for chat, and users report broken text selection, keyboard/tab order and wheel scrolling with the inverted hack.
- Keep per-channel state: `items` (stable message IDs), `heights` cache, `prefix` sums, and one anchor: either `Pinned` (to the end) or `Item(id, dy)` where `dy` is the pixel offset of the item's top above the viewport top.
- Never store "scrollTop" as the source of truth across data changes. After every structural or height change, recompute `scrollTop` from the anchor, before painting the frame.
- Pin only when the user is near the end (`distance_to_bottom <= 32 px`, ~1-1.5 lines, or 80 px like TanStack's default if you prefer more forgiveness) AND the last scroll gesture was not upward. An explicit upward scroll/drag/key unpins immediately; own send re-pins and jumps to bottom.
- Reserve media size from server metadata before any bytes arrive. Treat missing dimensions as a fixed-ratio placeholder, not auto-height.
- Grow from flat prefix sums to a Fenwick tree when a channel has more than ~2k loaded items. Prepend rebuild is O(n) once per page; measurement updates are O(log n).

## Concrete algorithm

State per open channel:

```
items:      array of {id, kind, version, ...}          // stable server IDs
height:     map id -> measured_px (plus width+version used)
prefix:     prefix[i] = y of item i's top, total = prefix[n]
anchor:     Pinned | {id, dy}                           // dy = scroll_top - y(id) at last layout
pin_radius: 32px
```

Layout helpers: `y(id)` = prefix at index, `index_at(y)` = last i with prefix[i] <= y.

Rules, applied in this order in one UI tick:

1. **Initial load / switch channel**: load latest page, set anchor `Pinned`, compute `scroll_top = max(0, total - viewport_h)`. Paint only after this.
2. **Append at end** (live message, edit that adds lines, streaming token):
   - If `Pinned`: `scroll_top = max(0, total - viewport_h)` after updating heights; bottom stays glued even as the last item grows (TanStack: end anchoring handles streaming growth).
   - If not pinned: leave `scroll_top` alone; anchor stays on its item. Show a "N messages below" / jump-to-latest pill; count increments.
3. **Prepend older page** (k items at front):
   - Before inserting, if not pinned capture anchor from current geometry: `i0 = index_at(scroll_top)`, `anchor = {items[i0].id, scroll_top - prefix[i0]}`. If pinned, keep `Pinned` (later prepends at the top do not move the bottom).
   - Insert items, rebuild `prefix` for the new array, find `i0' = index(anchor.id)`, set `scroll_top = prefix[i0'] + anchor.dy`. Same-frame application means zero visible jump.
   - Trigger the next page from a sentinel: request when `scroll_top - prefix[0] < 2 * viewport_h` and `oldest_loaded_id != last_requested_id`; do not fire again while a request is in flight. Never trigger from "first rendered index == 0" alone, or the virtualized range flicker re-requests in a loop.
4. **Single item height change** at index `j` (image decoded, code block expanded, edit, streaming, highlight):
   - Update `height[id]`, apply `delta = new_h - old_h` to the Fenwick/prefix.
   - If `Pinned`: re-pin to bottom (rule 2).
   - Else anchor id `a` at index `ia`:
     - `j < ia`: item moved above the viewport; `scroll_top += delta` (same as recomputing from `anchor.id, anchor.dy`).
     - `j == ia`: keep item top fixed; do not adjust (content grows downward under the reader).
     - `j > ia`: no scroll change.
   - Recompute `scroll_top = y(anchor.id) + dy` is the unified version; for `j == ia` `y` changes, so hold `dy` fixed (top of anchor stays), not the old scrollTop.
   - Remeasure only visible items; one correction pass per frame. Do not run a feedback loop that chases total height (source of flicker/jump reports).
5. **Viewport resize** (window, sidebar, composer grows):
   - Width change invalidates width-dependent cached heights (text rewrap, media scaling). Re-layout, then if `Pinned` set bottom; else restore `y(anchor.id) + dy` after re-measured visible heights.
   - Composer growth changes `viewport_h` only: pinned stays bottom; unpinned keeps `anchor.id + dy` (do not treat it as a scroll).
6. **Delete / retract**: remove item; if it was the anchor, pick the next surviving item and keep its top at the same viewport y; if pinned stay pinned.
7. **Render window**: `first = index_at(scroll_top - overscan_px)`, `last = index_at(scroll_top + viewport_h + overscan_px)`, `overscan_px = viewport_h` (about one screen). Draw only `first..last` at `screen_y = y(i) - scroll_top`. Offscreen heights come from cache or estimates; visible items use real text/media layout and write back to cache keyed by `(id, version, viewport_width, font_scale)`.
8. **Estimates** (must be close to avoid scrollbar/total-size jitter): text = wrap each hard line at `floor(avail_width / char_advance)` and multiply by line height (or use the same text shaper); image/video = reserved box from rule 9; code blocks start collapsed at one fixed height; tables/embeds = fixed placeholder height until measured. Cache the estimate too.

## Image and video size reservation

- Attachments in the server API must carry `display_width`, `display_height` (EXIF orientation already applied, so orientations 5-8 are transposed), `mime`, and ideally a blurhash/thumbhash or tiny poster. This is a protocol decision to reserve now (see topics 25 and 42/44).
- Client box: `w = min(natural_w, max_media_w, viewport_w - gutters)`, `h = w * natural_h / natural_w`, then clamp to `max_h` (e.g. `min(400px, 0.5 * viewport_h)`) with `contain`/`cover`; the box is fixed before load. Draw thumbhash/placeholder color inside. A load that matches metadata changes zero pixels of layout.
- Unknown/malformed dimensions: reserve a fixed placeholder (e.g. 16:9 or a fixed 240px height) and then use rule 4 when the true size arrives. Always cap decode size and aspect ratio to avoid a 1x100000 image forcing a huge box.
- Videos reserve the same box from metadata plus duration badge; poster frame fills it.

## Test vectors (assert in unit/property tests)

- Prepend 50 items of mixed heights while anchor is item #7 at dy 13: after layout, item #7's screen y is unchanged (0 px drift).
- Height of item above anchor grows by 120 px: `scroll_top` grows by 120 px; anchor screen y unchanged.
- Anchor item itself grows 80 px: its top screen y unchanged; next item moves down.
- Pinned, last item grows 37 times during streaming: distance from bottom stays 0 after every frame.
- Unpinned, 10 messages arrive: anchor screen y and scroll_top unchanged; badge count 10.
- Image loads with reserved box equal to metadata: height cache delta 0. Image without metadata: rule 4 keeps anchor fixed.
- Window narrows 200 px: anchor message stays at same screen y after rewrap.
- Property: for any append/prepend/height-change sequence, if not pinned then `screen_y(anchor.id)` is invariant; if pinned then `total - scroll_top - viewport_h == 0`.

## Evidence

- TanStack Virtual chat guide and release post: end anchoring (`anchorTo: 'end'`), `followOnAppend`, `scrollEndThreshold: 80`, stable message keys required, streaming growth pinned only when already at end, and explicit recommendation against `column-reverse`/inverted transforms/manual `scrollTop += delta`: https://tanstack.com/virtual/latest/docs/chat and https://tanstack.com/blog/tanstack-virtual-chat
- TanStack discussion #195: years of real chat cases. Inverted `scaleY(-1)` fix breaks selection, tab order and wheel; prepend anchoring by keyed visible item; double-scroll/flicker from inaccurate estimates; images missing at measurement time are the recurring cause of jumps; collaborator confirms normal DOM order + end anchoring: https://github.com/TanStack/virtual/discussions/195
- Prepend-by-anchor algorithm with a stable item key and scroll-to-item-offset, retries until measurements settle (dirty/retry loop symptom): comments in the same discussion (novykh, piecyk). Keep-bottom-distance variant (`totalSize - scrollOffset` saved, restored after prepend): zcfan comment.
- Browser scroll anchoring exists by default and adjusts scroll position for content inserted above the viewport, with `overflow-anchor: none` as opt-out; useful precedent, but native Blood UI has no built-in equivalent, so Hearth must implement rules 1-8 itself: https://developer.mozilla.org/en-US/docs/Web/CSS/overflow-anchor
- CSS Scroll Anchoring spec: https://drafts.csswg.org/css-scroll-anchoring-1/
- Matrix proposal SPEC-85 / EXIF tickets: display width and height should be reported in display orientation (swap for EXIF orientations 5-8) so clients do not rotate after reserving space: https://matrix.org/jira/browse/SPEC-85
- React Native `maintainVisibleContentPosition` and Stream's Android wrapper show the same "keep visible content position on prepend" primitive and that platform support has historically been uneven: https://www.npmjs.com/package/@stream-io/flat-list-mvcp (UNVERIFIED current React Native docs).

## Risks

- Native UI has no browser `overflow-anchor`: every layout change must go through the anchor code path or the timeline will jump. Route all mutations through one reducer so no caller touches `scroll_top`.
- Feedback loops: measuring a visible item can change total height, which can change the render window, which measures another item. One correction pass per frame and stable keys/versions are required; add a frame budget/counter test.
- Momentum/touch scrolling: applying prepend correction during an active drag caused stuck/ignored prepend in TanStack's iOS report; decide whether to freeze incoming prepends until gesture end or adjust the drag origin too. Keep the anchor item in memory during drag.
- Heights are width-dependent; forgetting to invalidate the cache on resize or font-scale change leaves stale estimates and scrollbar jumps.
- Huge or malformed media dimensions can force giant reserved boxes; clamp and validate server metadata.
- Flat prefix arrays are O(n) per height update; switch to Fenwick/block sums before very long sessions, and evict cached heights per channel.
- Exact pixel behavior above is derived design, not yet tested in a Blood `pkg/ui` virtual list; validate with the topic 46 spike before locking the API (UNVERIFIED in Hearth).
