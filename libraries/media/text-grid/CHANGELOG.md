# Changelog: text-grid

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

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
