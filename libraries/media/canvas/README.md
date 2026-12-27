# canvas

Status: experimental (0.1.0). Decision 0244 (the operations the zoned display draws).

Names: target `vtr::canvas`, include `<vtr/canvas/...>`, namespace `vtr::canvas`.

2D drawing on a back buffer in RAM, for a framebuffer someone else found: filled and
rounded rectangles, anti-aliased rings, arcs with round ends and strokes (a check, a
cross), alpha blending in linear light, and text in text-grid's vtr-8x16 font; then the
changed rectangles copied to the framebuffer in its pixel format. On it, the zoned
display: a log sink that draws `log`'s operations as they live. Portable and freestanding:
it names no firmware or device, allocates nothing, and draws only when asked. It is not a
general vector renderer (no paths, curves beyond circles, gradients or images).
[USAGE.md](USAGE.md) shows it in use.

- A surface: 32-bit 0x00RRGGBB pixels the caller owns, with a clip rectangle that every
  call respects, whatever coordinates it is given.
- Shapes covered by the share of each edge pixel they take (a signed distance from the
  pixel's centre to the outline), blended in linear light.
- Blending in linear light through two tables made at compile time (light.hpp says why
  linear light and not Oklab).
- Text in the text grid's font at integer scales, clipped, cut to a width with an
  ellipsis; what the font lacks draws as U+FFFD.
- Presenting a rectangle to any GOP pixel format (a line copy for QEMU's BGR 8:8:8:8),
  writing the framebuffer once and never reading it.
- `zoned_sink`: a status bar (the host's text, the operations in flight, the core's busy
  share when the host gives one, the operations served), a waterfall of the last seconds
  with a lane per category, or per several (`lane_spec::categories`: each bar in its own
  category's colour, each line in its own zone), that grows with its overlapping
  operations, and zones (full
  width or side by side) of evolving lines (an activity ring, then a check or a cross); a
  live line pinned at its zone's foot until it ends; open lines marked unknown after a
  ring's drops; only what changed repainted, nothing for a still screen.
- What a live operation waits on (a wait record, decision 0244 A4) after its state
  ("probe 2 of 3 · timer, 180 ms left", or the wait alone when both do not fit), its
  deadline counted down at the paints the row has anyway, no time once it is past, gone at
  the wait's end and at the operation's next state.
- With `zoned_config::scan_code`, a QR code at the bottom right of the last row of zones
  (the host's address for a phone to open, from `qr`), with a caption under it: in the
  last zone's corner, the rows beside it stopping short of it and those above it whole,
  or, where that row's zones are stacked, in a column beside them; drawn again only when
  the host gives another code or caption.
- With `zoned_config::chain`, the newest request's chain marked: a strip of its lane's
  colour at the left of the rows of that request (the newest start in a `served` lane not
  under another request), the operations it runs under and those under it, by the
  records' parent ids, each step within `chain_depth`.
- With `zoned_config::visitor_key`, a visitor's own requests say "you" at their label's
  end: the visitor is the tag after the key in the newest request for the stream a page
  opens (`visitor_stream`), so two pages behind one address are told apart.

API: `vtr/canvas/surface.hpp` (`surface`, `rect`, `color`, `fill`, `blend`, `cover`),
`vtr/canvas/shapes.hpp` (`point`, `fill_rounded`, `arc`, `ring`, `stroke`, `check`,
`cross`), `vtr/canvas/light.hpp` (`linear_of`, `srgb_of`, `srgb_code`, `mix_light`),
`vtr/canvas/text.hpp` (`draw_text`, `draw_glyph`, `text_width`, `glyph_count`,
`glyph_width`, `glyph_height`, `max_scale`), `vtr/canvas/present.hpp` (`present`),
`vtr/canvas/zoned_sink.hpp` (`zoned_sink`, `zoned_config`, `lane_spec`, `lane_category`,
`zone_spec`, `zoned_palette`, `line_state`, `zoned_stats`, `paint`, `zoned_status_source`,
`frame_interval`, `zoned_status_period`, `scan_corner`, `scan_base_version`,
`scan_max_version`, `max_lane_categories`,
`chain_depth`, `visitor_tag_bytes`). The drawing needs `core`, `fmath` and text-grid's
font; the zoned sink also uses `log` and its timers, and `qr`'s module view for the scan
code, which the host keeps in its `scan_corner` and gives each paint.

Example: `examples/zoned_display.cpp` (a web server's operations on a 1280 by 800 screen
in memory, two of its zones side by side, what each zone shows, and the screen saved as an
image).

Standards: IEC 61966-2-1 (the sRGB transfer function); UEFI 2.10 12.9 (GOP's pixel
formats, through text-grid's `pixel_format`).

Untrusted input: log text (peers' names, paths and messages) as UTF-8, and records in any
order; fuzzed by `canvas_zoned_fuzz`.

Footprint gate: `canvas_footprint`.

## Files

- `include/vtr/canvas/surface.hpp`: the surface, rectangles, fills and the one-pixel
  blend.
- `include/vtr/canvas/light.hpp`: the sRGB and linear-light tables and the mix.
- `include/vtr/canvas/shapes.hpp`: rounded rectangles, arcs, rings, strokes, the check and
  the cross.
- `include/vtr/canvas/text.hpp`: text in the vtr-8x16 font.
- `include/vtr/canvas/present.hpp`: the copy of a rectangle to a framebuffer.
- `include/vtr/canvas/zoned_sink.hpp`: the zoned display's sink, its config and palette,
  and its paint task.
- `include/vtr/canvas/zoned_layout.hpp`: the zoned display's layout constants, which
  `tools/test-runner/screen_text.py` reads from this file to find the same places.
- `include/vtr/canvas/detail/zoned_places.hpp`: the zones' places and the code's corner,
  shared by the layout and `zoned_config::valid()`.
- `include/vtr/canvas/detail/zoned_waits.hpp`: the state column of a waiting row, which
  the drawing writes at each paint and the tests read.
- `src/present.cpp`: the copy, one loop per pixel size.
- `src/zoned_sink.cpp`: the zoned display's model: records into lines and bars.
- `src/zoned_draw.cpp`: the zoned display's layout and drawing.
- `tests/canvas_scan_test.cpp`: the scan code's corner, read back from the framebuffer.
- `tests/canvas_lanes_test.cpp`: a lane of several categories, and the room fewer lanes
  leave to the zones.
- `tests/canvas_chain_test.cpp`: the newest request's chain, by row and by pixel.
- `tests/canvas_visitor_test.cpp`: the visitor's rows, by row and by pixel.
- `tests/canvas_wait_test.cpp`: what a waiting row shows, and when the wait goes.
- `tests/canvas_frame.hpp`: a surface framed by guard pixels, for the clipping checks.

## Ownership, cancellation, allocation

The caller owns a surface's pixels and the framebuffer; both must outlive the surface and
the sink. Nothing allocates. Every drawing call is synchronous and runs to completion.
One core: a surface or a sink is not for two cores at once nor for an interrupt handler;
records from several cores reach the sink through `log`'s drain, which serializes them.

`zoned_sink` copies its config; the config's lane and zone spans (and their names) must
outlive it. The `paint` task is one coroutine frame for the sink's life; it ends at its
next suspension after `stop`, and its wake-up source is registered with the sink only
while it sleeps.

### Errors

Nothing throws: every function is `noexcept` and has no failure. Coordinates outside the
surface are clipped, an invalid surface or config draws nothing (`zoned_sink::drawing()`
says so), text a peer chose draws as its glyphs or U+FFFD, and records the sink cannot
place (an end of an operation it never saw, a zone with every slot live) are counted
(`zoned_stats::orphans`, `untracked`), never refused: they are input a peer controls
(decision 0096 item 4). No conversion boundaries.

## Limits and frames

A surface's sides are at most `surface::max_side` (32,768); text scales 1 to `max_scale`
(16); a rounded rectangle with an edge past 2^30 draws nothing. The zoned sink needs at
least `min_width` by `min_height` (640 by 400), holds at most `max_lanes` (8) lanes and
`max_zones` (4) zones, `zone_lines` (32) lines per zone and `lane_bars` (48) bars per
lane, and keeps `label_bytes` (64) of a label, `state_bytes` (48) of a state and
`wait_bytes` (32) of what a live line waits on, a longer text cut at a character's
boundary to end in an ellipsis. A bar is at least `bar_min_width` (8) pixels wide at scale
1, so an operation of microseconds is a mark. Overlapping bars of a lane stack in at most
`lane_slots` (3) sub-rows of 10-pixel bars at scale 1: the lane grows from 24 pixels to 33
and 44 while idle lanes shrink to 18 (their names' rows), all inside the waterfall's
height of 24 pixels a lane; when the busy lanes want more than that holds, the busiest
gives up sub-rows first. A lane's height moves 3 pixels a frame. A bar with no sub-row
drawn is counted in the lane's "+N" badge, and a one-shot event is a tick that takes none.
Zones side by side (`zone_spec::beside`) split their row's width, or its height on a
screen under 1200 pixels wide at scale 1; a row under 700 pixels has no start-time column
and a state of 24 glyphs instead of 28, and one under 900 its start to the second and the
state of 24 (an 800-wide screen's). A zone shows at most `zone_lines` rows. A lane holds
at most `max_lane_categories` (8) categories.

The scan code's corner is 160 pixels wide at scale 1 (`layout::code_width`); the square is
132 (33 modules of 4) and its caption 16 under a gap of 4, 152 in all. A last row of zones
shorter than that draws the caption alone, the address being the status bar's too: with
four lanes and three zones, the last two beside each other (hello-web's), that is a screen
under 596 pixels high when the zones sit side by side (1200 pixels wide or more at scale
1), and under 520 when they are stacked (640 by 480 and 1280 by 576 draw no code; 1280 by
800, 1024 by 576 and 800 by 600 do). `valid()` refuses `scan_code` when a 1280 by 720
screen's last row cannot hold the code. A version 3 code (29 modules, an IPv6 address's)
makes the corner 168 high while it is shown: a row that holds 152 but not 168 draws its
caption alone then.

The sink's object holds all of it (41,856 bytes on x86-64 with GCC and Clang, 41,808 on
Cortex-M, 40 of them a line's wait); the scan code and its caption are the host's
`scan_corner` (a view of the host's symbol, 48 bytes of caption), which
`zoned_sink::paint` and the paint task take at each paint, so the sink holds nothing of it
with or without `scan_code`, and the back buffer is the caller's (3 MiB at 1024 by 768).
The paint task draws a frame at most every `frame_interval` (50 ms) while something moves
and asks for the status every `zoned_status_period` (1 s); a still screen wakes once a
second for the status alone.

## Known hazards

- A zone with every slot holding a live line counts later operations in flight without a
  line (`untracked`); they are not drawn until slots free.
- Ending an operation whose start the sink never saw changes no line; after a drop warning
  the lines it left open show "unknown" until their end arrives, if it does.
- A lane with more than `lane_slots` operations overlapping, or with every lane busy at
  once, draws the extra ones only as a count ("+N"), live ones first (a live bar past the
  drawn sub-rows takes an ended bar's row), and a bar keeps the sub-row it started in, so
  a lane stays tall while any of its bars in the window uses the last.

## Not supported

Paths and curves other than circles, gradients, images, sub-pixel text, fonts other than
vtr-8x16, rotation, reading the framebuffer, big-endian framebuffers (a pixel encoded per
pixel is still written least significant byte first), more than 8 lanes or 4 zones.

## Verification

- `canvas_test` (23 cases): linear light against the sRGB formula and the round trip of
  every code, every linear value to its nearest code through the 1 KB table, blending at
  0, 255 and between, the surface's refusals, fills and text clipped at every edge and at
  the integer limits, the clip, text pixels per font bit and scale, U+FFFD, the ellipsis,
  and presenting in three pixel formats with the stride untouched.
- `canvas_zoned_test` (34 cases): the status bar's busy share (none until given, at most
  100%), a frame copied to the screen in one pass once drawn whole, records into lines
  (start, progress, status, done, failed, cancelled, event, drops, a progress after the
  end added to the end's text), operations live at once among events counted in flight, an
  end's text without its start's repeated (and a colon after it), long labels cut with an
  ellipsis, a bar's least width and its place at the window's edge, a live bar's bright
  head and an ended bar's faint fill, a live bar past the drawn sub-rows taking an ended
  bar's row but never a live one's, a lane's sub-rows and its "+N" badge, a lane's height
  with 1, 2, 3 and 8 bars and with every lane busy, its step a frame within the height, an
  event's tick, zones side by side, pinning, slots run out, counts, the marks' pixels,
  repaint only of what changed, and the paint task's timing.
- `canvas_scan_test` (12 cases): an 800-wide screen's whole rows with their starts to the
  second and the narrow state, the rows beside the code's column or another zone without;
  the scan code read back module by module with its quiet
  zone and caption, in Time's corner side by side at 1280 by 800 and in a column beside
  the stacked zones at 800 by 600, no zone text under it and the tracks to the margin;
  Time's rows above it drawn whole and those beside it short of it; a
  screen too short drawing the caption alone, the status bar's address still drawn; drawn
  again only for a new code or caption; a blank corner without one; an IPv6 address's
  version 3 code growing the corner in both layouts and a version 2 one shrinking it back,
  the rows and the status bar drawn again, and none past `scan_max_version`; none without
  `scan_code`, the rows running under its place, and a corner given to such a sink neither
  read nor laid out; the paint task drawing a corner that changed after a frame;
  `valid()` at the last row's least height.
- `canvas_lanes_test` (4 cases): a lane of several categories drawing each bar in its
  own colour and each line in its own zone, its live count and "+N" counting all of them,
  the refusals of a category's zone and of too many, and four lanes against eight: the
  waterfall four lanes tall and each zone's rows grown.
- `canvas_chain_test` (5 cases): the newest request, two parents up, two below and one
  beside its fetch marked, a sibling on its connection not; a newer request taking the
  chain, one with no parent too, and a fetch a request starts not; the strip's pixels in
  each lane's colour and nothing else; a row that leaves the chain drawn again; none
  without `chain`. The bound of `chain_depth` keeps its mutant (no logger gives an id
  twice while it is shown).
- `canvas_visitor_test` (5 cases): the newest stream's tag marking its page's requests
  (after `?`, after `&`, at the label's end) and not another page's from the same address
  or a longer tag; a newer stream taking the visitor, one with no tag, one past
  `visitor_tag_bytes` or outside a served lane not, one of exactly that length taking it;
  the word's pixels at the label column's end and the row drawn again when no longer the
  visitor's; a label drawn, to the pixel, as its path without the key's parameters
  (first, between others, last, two in a row), the key outside a query left; none
  without `visitor_key`.
- `canvas_wait_test` (7 cases): a waiting row's state, wait and time left, the wait alone
  past the column's glyphs (at the edge), no time under a millisecond or past; a wait's
  deadline from its record; the wait gone at its end, the next progress and the end, none
  on an ended line; the row drawn again as its time left changes, not at the same instant.
- `canvas_zoned_screen`: the example's frame read back from its pixels by
  `tools/test-runner/screen_text.py`, the reader the images' QEMU tests use.
- `canvas_zoned_fuzz`: any sequence of operations and texts, the framebuffer's padding
  checked.

`tests/README.md` has the evidence per test; the mutations are in `tests/mutations.json`.

## Benchmarks

`canvas_bench`, 1024 by 768 in RAM, BGR 8:8:8:8; linux-clang (Clang 20.1.2, optimized),
Intel Core i7-4810MQ, 5 runs under the machine lock, 1-minute load 0.09 to 0.53 on 8
hardware threads; the fastest run's median:

| Benchmark | ns/op |
|---|---|
| an activity ring (radius 5.2, 2 wide) and its arc | 3,990 |
| a rounded rectangle 200 by 10, radius 5, blended at 140 | 17,239 |
| a line of 74 characters of text | 20,878 |
| present a whole screen (a line copy) | 263,382 |
| zoned: the first frame (everything drawn and presented) | 899,617 |
| zoned: a frame with one live line (its row and the waterfall) | 193,387 |
| zoned: a still frame (nothing drawn) | 228 |

At one frame per `frame_interval` while something is live, a live line costs about 0.4%
of a core; a still screen nothing but its once-a-second status.
