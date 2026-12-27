# raster tests

More on the Verification summary in `../README.md`.

## What they compare with

- `raster_shares.hpp`, `near_to`: a stroke with round ends by its definition, each place of a
  grid that is nearer to the curve than half the width. It shares the curve with the library
  (`smooth`), not the edges, slices or sums. The curve itself is compared with the function
  that its places were taken from.
- `../fuzz/plain_area.hpp`: an area as a polygon of many short pieces, and for each place of a
  grid how often that goes around it.
- `../fuzz/edge_area.hpp`, `sweep_parts::plain`: the area within a shape's own edges, by
  hundreds of slices in each column and the exact heights in each. It shares the edges
  with the library, and nothing after them. With a shape drawn with many times as many
  places it is the area within the curves.

A grid is off too: with 40 x 40 places by about 1/80 where an edge is nearly level.

What the README's tables say was measured with the last of these, with 1024 slices, over
12 to 400 shapes of each kind; the sound's wave in pictures from 320 to 3840 wide.

## Accuracy at bends

A stroke's sides go straight from step to step, so at a sharp bend the outer side would
leave out a part of the round corner. A disk at the bend fills it, where more than about
1/20 of a pixel would be left out. Of 1500 random strokes of up to 6 places, 0.5 to 12
pixels wide, half have no pixel that is off by more than 0.034 against a grid of 24 x 24,
which is itself off by up to 0.02, nine in ten none by more than 0.05, and the worst pixel
seen was off by 0.31, in a hairpin.

## Fuzzing

`raster_fuzz` allows 6 % of a pixel on average over those that a shape touches. Its first runs
found a stroke whose thousands of round-ended dashes took 40 s (now one line, since nobody sees
the gaps), and that a line standing exactly upright was off by 1/8 of a pixel.

One number in ten is odd, and the others are mostly places in the picture: with numbers of
any bytes alone, an odd one hardly ever came beside good ones, and an area whose first
place was at 3e38, which wrote outside the memory, went unfound. The same shape with its
places brought within `reach` must also give the same picture.

## Mutations

`mutations.json`; `tools/mutate.py --spec` runs it.
