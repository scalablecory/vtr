# 0268: How much of each pixel a shape covers, as a library of its own

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-27)
- Date: 2026-12-26
- Phase: 12q
- Governs: `libraries/media/raster/`, `tools/bench/include/vtr/bench/browser.hpp`

## Context

The website draws the curves of Contour's pictures itself, since a browser mixes the
colors of an edge by their numbers. The owner on the result (2026-12-26): "the new curve
rendering looks fantastic", and then that it be made a component, and after that faster.
On memory (2026-12-10): "it should not perform any of its allocation. it should get its
buffer from its caller, but it should tell its caller how much buffer it needs." The code
had a fixed room for edges, and left out in silence what was beyond 96 crossings in a
slice.

Its users: the site; a chart, gauge or icon on a screen without an operating system; a
program that writes a picture. All choices below are Claude's.

## Alternatives

- **A part of `canvas`.** Its shapes are drawn by distance, segment by segment, onto a
  surface of pixels. It does not build for 32-bit WebAssembly, and a program with pixels
  of another kind would carry its text and log. So a component of its own, which knows no
  color.
- **An upper bound of the memory from the number of places.** It holds for any input
  (`most_steps` for each piece), and is some 20 times what a chart needs.
- **A bitmap of samples for each pixel.** Simple and of a fixed size, but it counts: 16
  samples give 17 grays, which is what looked rough in the browser.

## Decision

- **1. Coverage, not color**: the library gives each pixel's share, column by column.
  Mixing, layers and pixels are the caller's. The curve goes through its places and is
  part of the library, since a chart's user has values and not edges.
- **2. Memory**: one block of the caller's bytes, at any address. A shape without memory
  counts; `bytes` then says how much the same drawing needs, exactly. How many edges a
  curve has cannot be said without going along it. `bytes_for` gives the size for a number
  of edges at compile time.
- **3. No silent limit**: a shape that lacks room covers nothing and says so. A slice of
  more than 32 edges is put in order in the shape's own list, without more memory, in n
  log n steps.
- **4. Input is never refused**: a place that is NaN or infinite is a gap; a place that is
  the same as the one before it does not count; places are held to 2^17 pixels from the
  corner, which keeps every number that becomes an integer in its range; a width that is
  not above 0 draws nothing. The steps for a piece have a bound, and dashes that nobody
  can see (shorter than a pixel, far outside, hidden by round ends) are not made one by
  one.
- **5. With canvas**: the caller hands each share to `canvas::cover`, as the guide's
  display does. Neither library depends on the other.
- **6. The benchmark is one source**: the same file is a program and a WebAssembly module
  (`vtr_browser_benchmark`), and one command prints both, since what is fast in one need
  not be in the other.
- **7. Exact where it can be, bounded where it cannot**: a column between two sides that
  do not cross is worked out from its edges at once; one of up to 64 edges is taken apart
  where nothing lies between them, and each part worked out so; what is left is cut where
  edges end or cross. With more than 31 such places it is looked at in 32 places, or 16 in
  a column with more than 64 edges. So a picture's usual columns cost least and are exact,
  at the price that a column with dozens of lines has no bound for its error. Fewer places
  for thousands of edges were tried: up to 3 times as fast, and the dense wave of a sound
  was off by up to 0.24 of a pixel, where it is off by 0.06.

## Consequences

A program that does not know its size draws twice, once to count: about a tenth of the
work. The website's module is 13.9 KB larger than with the drawing that it had before, for
items 3, 4 and 7 and for what was drawn wrong at sharp bends.

## Evidence

- 392 pictures of the site's two pages (light and dark, scales 1, 1.25, 1.5 and 2, knobs
  at many places, and while the line moves), hashed before and after: none differs.
- 6000 random shapes against the code before it with its limit lifted, 20.7 million
  shares: none differed, before the disks at sharp bends were added.
- Item 7: of the same 392 pictures 14,528 of 28,950,756 pixels changed by more than 1 of
  255, and the shares of all kinds of shapes measured are nearer to the exact area, on
  average and at most: `libraries/media/raster/README.md`, "How exact a share is".
- `libraries/media/raster/tests/README.md`: accuracy; what the fuzzer found.
