# text-grid

Not yet a component: the portable half of the hello-web showcase's display sink
(decision 0108, items 26 and 27; phase 12g, "The display sink"). Today it holds only the
font data; the text grid, palette, pixel formats and the component's CMake target,
tests and full README come with the library's own item.

## Files

- `font/vtr-8x16.txt`: the source of vtr-8x16, 115 glyphs of 8 by 16 pixels drawn for
  this project (the file's header gives its origin and license).
- `include/vtr/text_grid/font_8x16.hpp`: generated from it by `tools/font/gen_font.py`
  (`--check` in `tools/ci.sh deps`); data only, no lookup.
