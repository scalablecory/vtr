# Changelog: canvas

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Added: a live line shows what its operation waits on (a wait record, decision 0244
  amendment A4) after its state, or alone when both do not fit the state's column, its
  deadline counted down at each paint and no time once under a millisecond; the wait goes
  at its end (`waited`), at the next progress and at the operation's end. `row_view` gains
  `wait`, `deadline` and `until`; `wait_bytes` (32) bounds the wait's text. `zoned_sink`
  is 41,856 bytes on x86-64 (36,736 before) and 41,808 on Cortex-M: 40 bytes a line.
  Usage guide unchanged: a sink shows waits from the records a host writes; its examples
  write none.

- Changed: the host gives its `scan_corner` to each paint (`zoned_sink::paint(now,
  corner)`, `zoned_sink::dirty(corner)`, `canvas::paint(sink, timers, status, stop,
  corner)`) in place of `zoned_sink::scan_code(corner)`, which is gone: the sink holds no
  pointer to it, so `zoned_sink` is 36,736 bytes on x86-64 (36,744 before) with or without
  `scan_code`, and 36,688 on Cortex-M, where the pointer lay in padding. A sink without
  `scan_code` does not read a corner it is given.

- Changed: a zone row from 700 to 900 pixels wide at scale 1 (an 800-wide screen's whole
  row) shows its start time, to the second (`layout::short_start_width`,
  `short_start_glyphs`), with the narrow state; only a row under 700
  (`layout::narrow_row_width`, which was 900) has none.
- Changed: the scan code is the host's `scan_corner` (the code as `qr::modules`, a view
  that knows no version bound, and its caption), which `zoned_sink::scan_code(corner)`
  takes; the sink holds a pointer to it, so a sink without `scan_code` holds no code
  (`zoned_sink` 36,744 bytes on x86-64 with GCC, 112 fewer than 36,856). `scan_symbol` is
  gone: `scan_base_version` (2) is the corner's usual size, and a code up to
  `scan_max_version` (3, an IPv6 address's) grows the corner while it is shown, laid out
  and drawn again, then shrinks it back. Whether a code changed is the host's to know: the
  sink no longer compares modules.
  Usage guide unchanged: the guide's example draws no code; the image that does is
  hello-web's.
- Added: `lane_spec::categories` (`lane_category`, at most `max_lane_categories`): a lane
  of several categories, each bar in its own category's colour, each line in its own
  category's zone and with its own name, the live count and "+N" over all of them. A lane
  of one category, the default, draws as before; the sink's size is unchanged (36,856
  bytes on x86-64: the member index of a line and of a bar sit in their padding).
  Usage guide unchanged: the guide's lanes are one category each; hello-web's display is
  the example of an OTHER lane.
- Changed: the scan code moves from the waterfall's corner to the bottom right of the last
  row of zones (the last zone's corner, the rows beside it stopping short of it and those
  above it whole, or a column beside
  stacked zones), and the waterfall's tracks run the full width. `scan_code_lanes` is
  gone; `valid()` refuses `scan_code` when a 1280 by 720 screen's last row cannot hold the
  code, and a screen too short draws the caption alone.
- Added: `zoned_config::scan_code` and `zoned_sink::scan_code`: a QR code (`qr`'s
  version 2 symbol, `scan_symbol`) drawn in the waterfall's right corner with a caption
  under it, the lanes and their counts ending before the corner; `valid()` refuses it
  with fewer than `scan_code_lanes` lanes, whose height holds it. A config without it
  draws as before and keeps no code; its members are there, unused (a `scan_symbol` of
  82 bytes, the caption's 48 and three flags, in a sink of 35,520 bytes on x86-64), for
  a sink only hello-web's image builds. Depends on `qr`.
  Usage guide unchanged: the guide's example draws no code; the image that does is
  hello-web's.
- Added: `zoned_config::chain` and `row_view::chain`: the newest request's chain (the
  request, what it runs under and what runs under it, by the records' parent ids) marked
  by a strip of its lane's colour at each row's left edge (`layout::chain_strip`). Each
  line keeps its parent's id and each zone a flag per row, also without `chain`.
  Usage guide unchanged: its example marks no chain.
- Added: `zoned_config::visitor_key` and `visitor_stream`, `row_view::you` and
  `layout::you_glyphs`: a visitor's own requests (the tag after the key in the newest
  request for the stream) say "you" in their lane's colour at the label column's end.
  Each sink keeps the tag (`visitor_tag_bytes`) and each zone a flag per row, also
  without the key. With the key, a row's label is drawn without the key's query
  parameters, anybody's (`row_view::label` keeps them): the tag is a mark, not a path.
  Usage guide unchanged: its example has no visitor.

- Changed: a progress record after an operation's end (a web host's "acked at", a sent
  response's acknowledgment) is added to the ended line's text past a comma, where it was
  counted as an orphan (`zoned_stats::orphans`).
  Usage guide unchanged: its example logs no progress after an end.

- Changed: `zoned_sink::paint` copies a frame's parts to the screen after drawing them
  all, rows that follow one another joined into one rectangle (`zoned_stats::copies`),
  where each part was copied as it was drawn: a screen read during a frame saw the new
  status bar's count over the last frame's zone rows.
- Usage guide unchanged: `paint`'s use and the guide's examples are the same; only when the
  screen receives a frame's parts changed.
- The first version: a surface of 0x00RRGGBB pixels with a clip, fills, anti-aliased
  rounded rectangles, rings, arcs and strokes (a check, a cross), blending in linear
  light, text in text-grid's vtr-8x16 font, and presenting a rectangle to any GOP pixel
  format.
- `zoned_sink`: decision 0244's operations drawn as they live: a status bar, a waterfall
  of the last seconds and zones of evolving lines, painted by its task only while
  something moves.
- A line's state drops the start's text when a progress or end message repeats it (a
  request's end, "GET / HTTP/1.1 200", shows "200"); `zoned_sink::scale()` gives the
  scale its layout chose, for a host's start-up line.
- A label or state longer than its bytes ends in an ellipsis, cut at a character's
  boundary; a waterfall bar is at least `bar_min_width` wide with rounded ends, moved left
  at the window's right edge to show whole; overlapping bars of a lane stack in up to
  `lane_slots` sub-rows, the rest counted in a "+N" badge.
- `USAGE.md`, the usage guide, with its tested example `zoned_display`.
- A lane's height follows its overlapping bars (decision 0244, 12g (j3)): a busy lane grows
  up to `lane_slots` sub-rows of 10-pixel bars, idle lanes shrink to their names' rows
  inside the waterfall's fixed height, the busiest giving up sub-rows first when every
  lane is busy; heights move a few pixels a frame. A one-shot event is a tick across its
  lane's track and takes no sub-row.
- `zone_spec::beside`: a zone beside the one before it, the row's width split between
  them (`valid()` refuses it on the first zone), stacked in the row instead on a screen
  under 1200 pixels wide at scale 1. A row narrower than 900 pixels has no start-time
  column and a 24-glyph state; an event's label runs on into the state's column. An end
  that repeats its start's text and a colon shows what follows the colon. A status record
  (`log::site::quiet`) is a line's state as a progress is.
- Known hazards: a zone with every slot live counts later operations without a line; an
  end whose start the sink never saw changes no line; a lane past its sub-rows shows the
  extra operations only as a count.

Usage guide unchanged: the sub-rows, the badge and the cuts change no call or output it
shows.
- Usage guide updated: its example draws on 1280 by 800 with Time beside Network, as
  hello-web's display does, and paints ten frames so the lanes' heights settle before its
  screen is read back; its NTP end gives the offset alone, as the web host's does.
- A live waterfall bar has a bright head at its growing end, and an ended bar is drawn
  fainter than before, so a finished request's bar no longer reads as one in flight
  beside a zone whose header says it is idle. A live bar whose sub-row is not drawn (its
  lane at its share of a busy waterfall) takes the row of an ended bar, which goes to the
  "+N" count, so a lane never shows finished operations while hiding one in flight.

Usage guide unchanged: the bars' look changes no call and no text the guide shows.
- `srgb_of` is 1 KB (1024 entries, a linear value's top 10 bits), and `srgb_code` refines
  its code by a few comparisons to the code nearest the whole value, which `mix_light`
  now returns (it was the code nearest the value's 16-step bucket's middle).
- `zoned_layout.hpp`: the zoned display's layout constants, which `zoned_draw.cpp` draws
  by and `tools/test-runner/screen_text.py` reads from the header, so the reader cannot
  drift from the drawing.

Usage guide unchanged: the table's size and the layout's names change no call the guide
makes and no text it shows.
- `zoned_sink::busy(percent)`: the status bar shows "X% busy" between the operations in
  flight and those served once the host gives a share; a sink never given one draws as
  before. The bar's right part is `status_counts` wide (`zoned_layout.hpp`), so the host's
  text has 105 columns at 1280 pixels, 120 before.

Usage guide unchanged: the guide's example gives no busy share, and its status bar reads
as before.
