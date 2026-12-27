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
- `include/vtr/raster/detail/column.hpp`: one column, from its edges to the shares.
- `fuzz/plain_area.hpp`, `fuzz/edge_area.hpp`: the slow counts that the fuzzer and the
  tests compare with, by places in a pixel and by the shape's own edges.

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
- 24 bytes for an edge, 4 for each column and row. A curve has an edge on each side for at
  most every 1.5 pixels of its length, fewer where it hardly bends, and more in a sharp
  turn.
- A piece between two places has at most 148 steps (`shape::most_steps`), and with dashes
  one more for each end of a dash that is not far beyond the window. The number of edges
  in a column has no limit.
- A pattern of dashes shorter than a pixel is drawn one pixel long, with the same share.
- No coroutine frames. About 1.5 KB of stack for the edges of a column.

### How exact a share is

Measured against the exact area within the same curves, drawn with sixteen times as many
places. A share is off by, of 1:

| Shape | on average | at most |
|---|---|---|
| a chart's curves: lines 1, 2 and 6 wide, dashes, an area, two lines that cross | 0.0006 | 0.0054 |
| a line 6 wide with a peak so steep that it turns within a few pixels | 0.0008 | 0.025 |
| a line at the sides of a window with fractions of a pixel | 0.0017 | 0.031 |
| lines and areas through 6 random places in 40 x 30 pixels | 0.0014 | 0.22 |

The last are curves that turn back within a pixel or two, where the steps along the curve
are what is off. Upright sides lie where they are told, to 0.001.

A column of up to 64 edges is taken apart where nothing lies between what is above and
what is below, as between the lines of a chart, and each part is worked out by itself. A
part in which over 31 edges begin or end is not worked out exactly but looked at in 32
places from left to right, and a column with over 64 edges in 16, or more where edges
cross. **No bound is promised then.** Seen were, against the area within the shape's
edges:

| Shape | at most |
|---|---|
| the wave of a sound, 2 wide, a place at another height every 4 pixels | 0.060 |
| the same 1 wide, with 4 to 300 places for each pixel | 0.058 |
| 33 to 1025 areas below each other that begin and end in the same column; 32 are off by 0.001 | 0.062 |
| shapes of random lines with hundreds of edges in a column | 0.1 |
| 32 upright bars in one column, each 0.9 of the pitch wide | 0.1: 1 and not 0.90 |

The last can be off by more: bars as fine as the places looked at are met by all of these,
or by none.

### What a shape costs

A sweep goes through the edges of a column once for each slice, and puts them in order. An
ordinary curve has a few in each. A line that goes back and forth has all its turns in
each column, and somebody who chooses the places can make that slow. For a picture of 1920
x 1080, on a Ryzen 9 5950X with other work:

| Shape | edges | sweep |
|---|---|---|
| a wave from left to right through 2000 places | 544,000 | 25 ms |
| back and forth across the picture 250 times | 70,000 | 0.25 s |
| back and forth 1000 times | 279,000 | 1.7 s |
| back and forth 2000 times | 559,000 | 8.7 s |
| 40 places, 1920 wide with round dashes of a pixel | 1,043,000 | 29 s |
| the wave of a sound with 20 places for each pixel | 8,300,000 | 16 s |
| the same with 300 places | 122,000,000 | 530 s |

The last two are worked out from 48 columns. That is up to 27 µs for an edge. A program
that draws places from a network limits how many it takes, and the memory that it gives is
a limit too, since a shape that does not fit is not drawn (`bytes_for`). A sound with more
than some samples for each pixel is drawn as the area between the highest and the lowest
of each column.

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

- `raster_test` (17 cases): every share of a chart's shapes, of random ones, of steep
  lines that cross, of dense waves, and of lines and areas below and beside each other,
  against the area within the edges by a slow count;
  what a stroke covers against 40 x 40 places in a pixel that are nearer to the curve than
  half the width; dashes, crossings, areas, the window, and a sweep from a later column.
- `raster_input_test` (24 cases): the memory asked for, to the byte and with an edge less;
  hundreds of lines through a slice; NaN, infinity and far places; edges of any numbers;
  equal places, thousands in a pixel, a line that turns back; widths and dashes that are
  none; upright sides; sides that panic, and the largest picture.
- `raster_fuzz`: any bytes as numbers, odd ones among good ones, and places in a small
  picture against the slow counts of strokes and areas.
- `raster_bench_counts` limits the instructions of nine benchmarks, a hostile line's too.
- `raster_display_runs` holds the display's picture pixel by pixel.
  `vtr_freestanding_probe` has the calls on the no-OS presets, with 32 and 64 bits; the
  website's tests run it as WebAssembly.

The mutation spec is `tests/mutations.json`; `tests/README.md` has more.

## Benchmarks

`raster_bench`, as a program and as WebAssembly in a browser, side by side:
`tools/perf/browser_bench.py raster_bench`. First numbers, 2026-12-26, **not from a quiet
machine** (load 20; a run before it differed by up to a factor of two): Ryzen 9 5950X,
linux-clang, and headless Edge on the same machine; microseconds for the whole picture.
Each column holds the work of the one before it.

| Shape, 1163 x 432 | | edges | slices | shares | mixed |
|---|---|---|---|---|---|
| thick line | native | 24 | 165 | 195 | 309 |
| | browser | 17 | 151 | 159 | 253 |
| ten thin lines | native | 218 | 1375 | 1601 | 1687 |
| | browser | 153 | 1395 | 1700 | 2786 |
| dashed line | native | 25 | 118 | 126 | 169 |
| | browser | 30 | 159 | 137 | 209 |
| area | native | 12 | 148 | 168 | 605 |
| | browser | 13 | 171 | 167 | 559 |

| Shape, 2326 x 864 | | edges | slices | shares | mixed |
|---|---|---|---|---|---|
| thick line | native | 34 | 283 | 291 | 516 |
| | browser | 28 | 311 | 331 | 538 |
| ten thin lines | native | 260 | 2467 | 2945 | 4400 |
| | browser | 268 | 2738 | 3191 | 4523 |
| dashed line | native | 35 | 191 | 233 | 427 |
| | browser | 42 | 235 | 251 | 389 |
| area | native | 19 | 282 | 340 | 1210 |
| | browser | 21 | 366 | 429 | 1792 |

What the website's page does (`website_ink_bench`, load 13), in milliseconds, native and
in the browser: a step of a knob, for which only the thin gray lines stay, 2.3 and 3.4 at
1163 x 432, 11.8 and 9.9 at 2326 x 864; a step of the line that moves with the song 0.23
and 0.30, 1.6 and 0.71.
