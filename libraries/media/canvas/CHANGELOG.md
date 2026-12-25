# Changelog: canvas

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0 (unreleased)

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
- Known hazards: a zone with every slot live counts later operations without a line; an
  end whose start the sink never saw changes no line; a lane past its sub-rows shows the
  extra operations only as a count.

Usage guide unchanged: the sub-rows, the badge and the cuts change no call or output it
shows.
