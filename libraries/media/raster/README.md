# raster

Status: experimental (0.1.0). Decision 0268.

Names: target `vtr::raster`, include `<vtr/raster/...>`, namespace `vtr::raster`.

How much of each pixel a shape covers: a stroke along a smooth curve, a dashed one, or the
area between two curves. Its caller makes color of that. Portable and header-only; it
knows no color, screen or canvas, and [`canvas`](../canvas/README.md) goes well with it.
[USAGE.md](USAGE.md) shows it in use.

- A smooth curve through given places, with fractions of a pixel.
- Strokes of any width, flat or round ends, dashes along the curve.
- The area between two curves, with the same or another number of places.
- Lines of one shape that cross or lie on each other are no darker there.
- Shares worked out from areas, not counted: edges are smooth at any slope.
- Column by column, from any column on, for a picture of which a part changes.
- All memory is the caller's, and a shape says how much it needs.

API: `vtr/raster/shape.hpp` (`shape`, `dashes`, `ends`, `window`, `bytes_for`),
`vtr/raster/sweep.hpp` (`each_pixel`, `sweep`), `vtr/raster/curve.hpp` (`place`,
`smooth`).

Examples: `examples/raster_first.cpp` (a line in the terminal),
`examples/raster_display.cpp` (a chart and a gauge on a small display, with canvas),
`examples/raster_file.cpp` (a picture in a file).

Untrusted input: places, widths, dashes and windows of any value, which a program may take
from a file or a network; fuzzed by `raster_fuzz`.
Footprint gate: `raster_footprint`.

## Files

- `include/vtr/raster/curve.hpp`: places, and the smooth curve through them.
- `include/vtr/raster/shape.hpp`: a shape as a list of edges, in the caller's memory.
- `include/vtr/raster/sweep.hpp`: the shares of a shape's pixels, column by column.

## Ownership, cancellation, allocation

A `shape` works in the bytes that it was given, wherever they begin, and they must outlive
it. It keeps no place that it was given. A `sweep` works in the shape's memory: one at a
time for a shape, and nothing is put into the shape meanwhile. Nothing allocates, throws
or waits, so there is nothing to cancel.

A shape without memory only counts, and `bytes` then says what the same drawing needs. How
many edges a stroke has follows from its places, so it is not known before without going
along the curve; `bytes_for` is for a program that sets a limit of its own.

### Errors

- A shape that needs more memory than it has: `fits` is false, `each_pixel` returns false
  without a call, and a `sweep` has columns with nothing. It stays so until `clear`,
  `clip` or `use`.
- A side of a picture below 0 or above `most_side` panics.

## Limits and frames

- A picture has up to 32768 pixels each way (`most_side`). A place is drawn as at most
  131072 pixels from the corner (`reach`), and a width as at most 32768.
- 24 bytes for an edge, 4 for each column and row. A curve has an edge on each side for
  about every 2 pixels of its length, more where it bends.
- A piece between two places has at most 148 steps (`shape::most_steps`), and with dashes
  one more for each end of a dash that is not far beyond the window. The number of edges
  in a slice has no limit; n of them take about n log n steps.
- A pattern of dashes shorter than a pixel is drawn one pixel long, with the same share.
- No coroutine frames. About 0.5 KB of stack for the edges of a slice.

What a share is off by, at most, beside a smooth curve and one of 60 places in a picture:

| Where | Off by |
|---|---|
| beside a curve | 1/500 |
| beside a line that stands exactly upright | 1/32 for each side |
| an exactly upright flat end, or side of an area | 1/8 |
| the first and last row of the window, at a slope of 6 | 1/25 |
| where edges cross or end within a slice | more, in single pixels |

## Known hazards

- **A curve goes beyond its places.** It passes through each, and where it turns goes a
  little farther. Leave room for it, or for its line.
- **Mixing the numbers of colors makes edges rough.** A share is an amount of light:
  `canvas`'s `cover` and `mix_light` mix so.
- **A shape without room looks like an empty one** to a program that ignores what
  `each_pixel` returns and uses `sweep` without asking `fits`.

## Not supported

Text, clipping to another shape than a rectangle, corners (a curve is always smooth: draw
a stroke for each side of a polygon), joins other than round ones, a hole by the even-odd
rule, and mixing colors.

## Verification

- `raster_test` (11 cases): what a stroke covers of each pixel against a count of 40 x 40
  places in it that are nearer to the curve than half the width; steep and round-ended
  ones, dashes, crossings, the area between two curves, the window, and a sweep from a
  later column.
- `raster_input_test` (21 cases): the memory asked for, to the byte and with an edge less;
  hundreds of lines through a slice; NaN, infinity and far places; equal places, thousands
  in a pixel, a line that turns back; widths and dashes that are none; upright lines;
  sides that panic, and the largest picture.
- `raster_fuzz`: any bytes as numbers, and places in a small picture against a slow count
  of strokes and areas (`fuzz/plain_area.hpp`).
- `raster_display_runs` holds the display's picture pixel by pixel.
  `vtr_freestanding_probe` has the calls on the no-OS presets, with 32 and 64 bits; the
  website's tests run it as WebAssembly.

The mutation spec is `tests/mutations.json`; `tests/README.md` has more.

## Benchmarks

`raster_bench`, as a program and as WebAssembly in a browser, side by side:
`tools/perf/browser_bench.py raster_bench`. First numbers, 2026-12-26, **not from a quiet
machine** (load 10 to 20, so some are off by half or more): Ryzen 9 5950X, linux-clang,
and headless Edge on the same machine; microseconds for the whole picture. Each column
holds the work of the one before it, but for the edges, which are made once.

| Shape, 1163 x 432 | | edges | slices | shares | mixed |
|---|---|---|---|---|---|
| thick line | native | 18 | 160 | 204 | 315 |
| | browser | 22 | 182 | 195 | 260 |
| ten thin lines | native | 192 | 1623 | 1426 | 2427 |
| | browser | 169 | 1577 | 1797 | 2323 |
| dashed line | native | 29 | 121 | 101 | 154 |
| | browser | 29 | 156 | 165 | 245 |
| area | native | 10 | 135 | 146 | 388 |
| | browser | 14 | 163 | 171 | 581 |

| Shape, 2326 x 864 | | edges | slices | shares | mixed |
|---|---|---|---|---|---|
| thick line | native | 26 | 254 | 279 | 666 |
| | browser | 33 | 324 | 621 | 982 |
| ten thin lines | native | 246 | 2458 | 2774 | 4643 |
| | browser | 439 | 4680 | 5216 | 8231 |
| dashed line | native | 52 | 208 | 214 | 382 |
| | browser | 63 | 439 | 465 | 731 |
| area | native | 15 | 274 | 313 | 1515 |
| | browser | 37 | 582 | 614 | 3861 |

A whole step of a knob on the website's page is `website_ink_bench`
([website](../../../examples/website/README.md)).
