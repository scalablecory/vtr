# Changelog: exfat

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New (decision 0051): exFAT read and write over any `io::block_device`: the allocation
  bitmap, the up-case table (read compressed or not, its checksum checked), boot-region,
  entry-set and name-hash checksums, contiguous (NoFatChain) files and FAT chains, valid
  data length, rename; format; a read-only consistency checker; ordered metadata writes
  with documented crash guarantees. Known hazards: no repair, two handles to one file, a
  torn directory sector loses the entry set being changed in it.
