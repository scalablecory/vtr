# Changelog: fat

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New (decision 0050): FAT12, FAT16 and FAT32 with long file names, read and write, over
  any `io::block_device`; format; a read-only consistency checker; ordered metadata
  writes with documented crash guarantees. Known hazards: no repair, two handles to one
  file, short-name generation is quadratic.
