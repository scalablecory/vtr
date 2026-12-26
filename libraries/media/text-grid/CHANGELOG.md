# Changelog: text-grid

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `log_sink` draws an operation's records as `log::console_sink` prints them (decision
  0244): the mark (`>`, `~`, `<`, `x`) in its kind's colour, `#` and the operation's
  number, an end's elapsed time, a start's parent as `(in #N)`.
- Usage guide unchanged: its log example logs events only, which draw as before.
- `log_sink` and `marked_log_sink` draw no row for an operation's status (decision 0244
  amendment A2: `log::site::quiet`), as the console prints no line for it.
- Usage guide unchanged: its examples log no status.
- `log_sink` and `marked_log_sink` draw no row for an aside (`log::site::aside`), as the
  console prints no line for it.

- `USAGE.md`, the usage guide, with five examples whose output is tested; they replace
  `text_grid_example`.

- `text_grid_bench --paint-passes` samples maximum observed individual pass times
  for initial painting and twenty scroll repaints at five framebuffer sizes.

- `log_sink` and `marked_log_sink` draw a line's time as it was when its record was
  logged: their offset setters take the change's instant (`log::line_clock`), so the
  display draws a record as the console printed it though the offset changed in between.

- `marked_log_sink`: a `log_sink` that also draws an approximate UTC, `~HH:MM:SS.cc`, as
  the console's marked sink does (decision 0108 amendment A4).

- A paint is passes of at most `paint_pass_pixels` (`grid::paint_pass`, `pass_rows`,
  `passes_per_screen`, `painted`; `grid_stats::passes`, and `paints` now counts whole
  paints), the first paint's background included; the `paint` task yields after each
  pass that leaves work, at most a screen's passes a paint (two for the first), and needs
  a scheduler with `yield()` (`paint_scheduler`).

- Experimental (decision 0108, items 26 and 27): the vtr-8x16 font (117 glyphs, `±` and
  `×` among them) with `glyph_index`; `decode_utf8` with maximal-subpart U+FFFD; pixel
  formats as channel masks and the 16-colour palette; `grid`, a status line over a
  scrolling, wrapping log in a ring of cell rows, painted write-only and dirty rows only
  into a caller's framebuffer.
- `log_sink` and its `paint` task (decision 0108 item 26): records as the console's lines
  in its colours, the host's status line, at most one paint per 50 ms. The library now
  depends on `log`.
- `text_grid_render_fuzz` reaches scale 2; cases for storage of any contents and a status
  line marked after a log row.
