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
- Known hazards: "A curve goes beyond its places", "Mixing the numbers of colors makes
  edges rough", "A shape without room looks like an empty one".
