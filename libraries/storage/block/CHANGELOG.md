# Changelog: block

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New: `block::write`, `block::read` and `block::flush` (`read_write.hpp`), a program's
  bytes to and from any disk in one line, without a lease and without a result to look at.
  For a disk without a block, such as a slot in which no card was looked for, they throw
  `io_failure` (`not_connected`).
- New: `block::simulated_disk`, the simulated device made in one line, whose queue and log
  grow, and `block::at_every_cut`, a program tried against a power cut at each of its
  writes.
- New: `block::slice_of`, a part of a disk that throws where the disk does not have it.
- The guide and its programs use these: the first program tries a system image's writer at
  every power cut. `block_target` is part of `block_first` now.
- `memory_device`: a write over one that is still on its way writes back only that one and
  the older ones that share a block with it, where it wrote back all, which hid a missing
  flush of others.
- `medium_stays` of `memory_device`, and of a `slice` over such a device: nobody can take
  the medium out, so a `fat::drive` takes it without `find_medium()` (decision 0262).
  Usage guide unchanged: a program says nothing about it, `fat::drive` asks.
- The example `block_file` says that the image cannot be read, where it said that it does
  not fit.
- `memory_device` keeps no more than `io::block_device` promises, so a program's test may
  fail where it passed. A flush covers the writes that had completed, not those in flight;
  a flush that fails loses some of what it covered, and the next one succeeds
  (`memory_options::failed_flush_loses`, on by default); a power cut can tear a FUA write
  on its way, or any write on its way to a disk without a cache.
- New: `memory_options::flush_lies`, a disk that says yes to a flush and does nothing.
  Usage guide unchanged: no program can be right on such a disk.
- New: `memory_device::torn_blocks_fail()`. What a cut has torn fails its reads until it
  is written again, as on most drives, by sectors of one block or of several.
- New: `flush_state.hpp` and `cached_sector::unflushed`: which sectors of a file system's
  cache a failed flush has to have written again, and whether writes are lost (used by
  `fat` and `exfat`; decision 0241). New: `testing/failed_flush.hpp`, sweeps that fail
  each request of a file system's changes, of a mount and of an unmount.
- A usage guide, `USAGE.md`: a system image written so that no half of it ever starts, on a
  disk in memory with the power cut at each write, and on a file. For a value that is kept
  through power cuts it points to `kept`. Its examples replace `block_example`.
- New: `testing/torn_writes.hpp`, sweeps of power cuts that tear the write they interrupt
  (was the `fat` tests' own; used by `fat` and `exfat`).
- New: `testing/kept_files.hpp`, whether a file system's repair kept the files that the
  damage did not touch (used by the `fat` and `exfat` repair fuzz targets).
- New: `sector_cache.hpp`, a file system's cache slot, which one it gives up, and the
  places of the sectors that no flush has covered (used by `fat` and `exfat`).
- New: `sector_run.hpp`, what a file system with a sector cache needs to move a run of
  sectors in one request past that cache (used by `fat` and `exfat`).
- New: `testing/fenced_device.hpp`, a device that counts the requests past a volume's end
  (was the `fat` tests' own; used by both fuzz targets).
- New: `testing/overwrite_mark.hpp`, the mark by which a disk's owner lets a demo
  overwrite it.
- 13j E8 Block devices (decision 0096): `memory_device` throws its failures
  (`io::block_failures`); a write to a read-only device is `state_conflict`
  (`read_only`), was `unsupported`. `legacy.hpp`'s `block::legacy::memory_device` keeps
  the old form for unconverted callers.
- New (decision 0051): `block::memory_device`, a simulated block device with a volatile
  cache and power-loss injection (unflushed writes lost, torn or reordered), bit flips,
  failing ranges, stalls; `block::slice`, a window onto part of a device.
- Storage review fixes (2026-12-11, `plan/reviews/2026-12-11-p12-storage.md`): a torn
  write lands in any arrangement decision 0051 allows (each block old, new, or new bytes
  before, after or between old ones; any number of blocks torn), with the earlier shape
  kept as `tear_shape::new_prefix` (P12S-33); a write larger than the log (every write,
  with no log) stays unflushed and can be lost or torn instead of being written through
  (P12S-33); `power_faults::keep` and `lose_every_unflushed_write`; a failing range
  whose end is past 2^64 reaches the end instead of failing nothing (P12S-9). Tests: a
  flush makes the writes before it durable (P12S-7), writes from a lease at offset 4 KiB
  (P12S-8, in the contract).
