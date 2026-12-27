# Changelog: raster

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental: how much of each pixel a shape covers. A smooth curve through places
  (`smooth`), strokes along it with dashes and flat or round ends, and the area between
  two curves (`shape`), in memory of the caller's; the shares column by column (`sweep`)
  or pixel by pixel (`each_pixel`). Decision 0268.
- Taken over from the website's drawing of Contour's curves, whose pictures stay the same
  to the bit. New are: any number of edges in a slice, where it left out what was beyond
  96; a shape that says how many bytes it needs; gaps for places that are no numbers, and
  defined answers for all other input; disks at sharp bends, where the outer side was cut
  off; and fine slices beside a line that stands exactly upright.
- Faster, and more exact: a column between two sides is worked out at once, one with
  several lines below each other line by line, and any other is cut where its edges end or
  cross, not into 4 or 16 slices of one width. Upright
  sides, flat ends and the edges of a window lie where they are told. A curve has fewer
  edges where it hardly bends, and more where it does, so a shape can need more memory
  than before: `raster_display`'s largest has 312 edges, where it had 256.
- Hundreds of edges in a column are put in order in half the steps. `raster_bench_counts`
  holds what nine benchmarks take, and the README says what a shape costs that somebody
  else chose, and which shapes have no bound for what a share is off by.
- Known hazards: "A curve goes beyond its places", "Mixing the numbers of colors makes
  edges rough", "A shape without room looks like an empty one".
