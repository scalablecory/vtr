# fat

Status: experimental (0.1.0). Decision 0051.

FAT12, FAT16 and FAT32 with long file names (Microsoft FAT specification, 2005-08-30),
read and write, over any `io::block_device`: a whole disk, or a partition through
`block::slice`. Portable and freestanding; no allocation.

- Files and directories by UTF-8 path: open (create, exclusive, truncate), read, write
  (extending, zero-filling a gap), truncate, mkdir, remove, stat, list.
- mkfs: the type by size or as asked, two FATs, an optional label; FAT32 with FSInfo and
  a backup boot sector.
- A read-only consistency check as `fsck.fat -n` makes it, and a repair (below).

API: `vtr/fat/fat.hpp` (`fat::volume`, `parse_boot_sector`), `vtr/fat/format.hpp`
(`fat::format`), `vtr/fat/check.hpp` (`fat::check`, `fat::repair`), `vtr/fat/name.hpp`
(UTF-8 and UTF-16, 8.3 and numeric-tail short names, the long-name checksum); each
header's comments give the contracts.

Example: `examples/fat_example.cpp` (format, a directory and a long-named file, read
back, listed, checked).

Untrusted input: the volume's contents (boot sector, FATs, directories, long-name entries), fuzzed by `fat_fuzz` and `fat_repair_fuzz`
Footprint gate: `fat_footprint`, `m1_footprint_uefi`

## Files

Header-only.

- `include/vtr/fat/fat.hpp`: `volume<D, CacheSectors>` with its sector cache, path
  operations, `file` and `dir_cursor`; `parse_boot_sector` and `layout`; `error`,
  `mount_options` and `volume_stats`.
- `include/vtr/fat/detail/fat_impl.hpp`: the bodies of `parse_boot_sector`, mount,
  sync, the path and the file operations.
- `include/vtr/fat/detail/fat_table_impl.hpp`: the bodies of the sector cache, the dirty
  flag, the FAT and the chain walks.
- `include/vtr/fat/detail/fat_dir_impl.hpp`: the bodies of the writes, directory
  entries and FSInfo.
- `include/vtr/fat/name.hpp`: 8.3 and long names: UTF-8 and UTF-16 conversion, case
  folding, validity, numeric-tail short names and the short-name checksum.
- `include/vtr/fat/format.hpp`: `format`: boot sector, FSInfo and backup for FAT32,
  zeroed FATs and an empty root.
- `include/vtr/fat/check.hpp`: `check` and `repair`, the read-only consistency check
  and the repair of a mounted volume, over a caller-supplied cluster bitmap; the bodies
  of the checker's walk are in `detail/check_impl.hpp`.
- `include/vtr/fat/detail/check_claims.hpp`: which of two entries keeps a cluster both
  claim.

## Crash consistency

FAT has no journal; what this library guarantees after a power loss, with a device that
keeps the decision 0051 contract (flushed and FUA writes survive; unflushed ones may be
lost, torn or reordered):

1. **Order.** Dirty sectors are written by `sync()` in three groups, each followed by a
   device flush: file data and the sectors of clusters allocated since the last sync (a
   new directory's first cluster included), then the FATs (every copy) and FSInfo, then
   directory sectors. A dirty FAT or directory sector the cache must evict makes a full
   `sync()` first. Data that reached the device between syncs (evicted from the cache, or
   written there directly by `write`) is flushed before the next FAT write.
2. **remove and shrinking truncate** make the directory change durable (a `sync()`)
   before any cluster is freed, so a cluster is never named by a durable entry and
   reused at once.
3. **What a completed `sync()` or `unmount()` wrote stays**, whatever happens after.
4. **Files and directories not changed since the last completed sync are never
   damaged**: a torn sector holds bytes of its old or new contents, and the entries of
   other files are the same in both.
5. After a power loss the volume mounts, and the checker (and `fsck.fat`) may find only:
   lost clusters (allocated in the FAT, named by no entry), FAT copies that differ,
   orphan long-name entries, and, for a file being written, truncated, created or
   removed when power failed, a size that disagrees with its chain or a chain that ends
   in a free cluster; and on FAT32 a FSInfo free count that disagrees with the FAT
   (`fsinfo_stale`). Never a cross-link and never a broken `.` or `..`. The volume's
   dirty flag is set while mounted for writing and cleared by `unmount()`, so a volume
   that was not unmounted says so (`was_dirty()`; `fsck.fat` reports it): FAT[1]'s
   clean-shutdown bit on FAT16 and FAT32, and on FAT12, which has none, bit 0 of the
   boot sector's `BS_Reserved1` (byte 37), where Windows NT and Linux keep theirs.
6. **A volume found dirty is not written until it is repaired.** A chain into a free
   cluster is one allocation away from a cross-link (the next file takes the cluster,
   and the file's next append writes into it), so a writable mount of a dirty volume
   sets `needs_repair()`, and every write (`open` with create or truncate, `write`,
   `truncate`, `mkdir`, `remove`) fails with `needs_repair` until `fat::repair()`
   succeeds. Reads work throughout. Repair walks the tree as the checker does and fixes
   what it finds: a chain that reaches a free, bad, out-of-range or already reached
   cluster is ended before it (the size then cut to the chain, or the entry's first
   cluster cleared when that one is unusable), a size the chain cannot hold is cut,
   orphan long-name entries are deleted, the entry changes are synced before lost
   clusters are freed (so a cut during repair never leaves a freed cluster named), FAT
   copies are rewritten from the active one, and FSInfo's count is recomputed. Then the
   volume takes writes, and `unmount()` clears the dirty flag. Repair refuses
   (`corrupt`, `unsupported`) a volume whose root chain starts in an unusable cluster or
   whose tree is deeper than `max_check_depth`: it stays readable and refuses writes.
   It leaves a wrong `..` (which a power cut never makes) as the checker reports it.
   The sweeps below check, after every cut, that repair leaves a clean volume and that
   writes after it (removes, then a file that reuses what they freed) keep it so.
7. **FSInfo is a hint.** Its free count is not trusted on a dirty volume, and a count of
   zero never refuses an allocation: the FAT is scanned, and `no_space` comes only from
   a scan that found nothing.
8. **Repair decides whose a cluster is before it changes anything.** A power cut leaves no
   two entries on one cluster; damage does. A file proves its clusters when its chain ends
   and has as many as its size needs; a directory, which has no size, when its first
   cluster begins with a `.` and a `..` that name itself and its parent; and either only
   in a directory that proves its own. An entry that proves nothing is cut before a
   cluster that another proves, wherever the two stand in the tree, so a wrong first
   cluster, size or link costs no other file anything. Two entries that prove one cluster
   with the same first cluster and size are one file under two names: the one found first
   keeps it, the other is left empty (a directory's second entry is deleted). Two whose
   claims differ cannot be told apart: repair changes nothing and fails with `corrupt`,
   and `repair_report::undecided` counts the collisions. Of entries that prove nothing the
   one found first keeps a cluster. A FAT32 root keeps its chain against any entry. A
   repair that fails leaves the volume refusing writes and marked dirty, also one mounted
   clean.

## Ownership, cancellation, allocation

The volume owns its sector cache (the caller's span, which must outlive the volume) and
lends one sector at a time to the device, awaiting each request. File data moves through
the cache, except for two or more whole neighbouring sectors, which go between the device
and the caller's lease in one request (Limits). Operations are not cancellable, must not
run concurrently on one volume (there is no lock), and each must finish before the volume
is destroyed. A `fat::file` is a plain value (first cluster, size, entry position): two
handles writing one file, or a handle kept across `remove` of its file, are not supported
(the volume cannot see them). `open` with `write = false` gives a handle whose writes fail
with `read_only`. No allocation; coroutine frames come from the default pool (the deepest
chain is a path lookup: `open`, `walk_to_parent`, `find`, `search`, `load`, `sector`,
`victim`, `sync`, `write_back`, the device's awaiter; `search` holds a 512-byte UTF-16
name and a scan state with another).

Work on cached sectors is done by plain functions; a coroutine is awaited only to bring a
sector in, which suspends on the device. Where symmetric transfer is not a tail call
(GCC at `-O0`), every awaited task that completes at once nests a frame on the stack
until something suspends, so a loop that awaited per cached slot overflowed the stack
on a directory of a few thousand slots.

## Limits

- Sector size: the device's block size, 512 to 4096 bytes; clusters up to 64 KiB (32 KiB
  when formatting).
- Files up to 4 GiB - 1 bytes (`too_large`); names up to 255 UTF-16 units; paths of any
  length (no `.` or `..` components: `invalid_name`).
- Long names compare case-insensitively for ASCII letters only.
- Short names are generated `BASIS~N` with N counting up until one is free (each try
  scans the directory, so creating many similar names in one directory is quadratic).
- One request moves whole sectors in neighbouring clusters, up to the device's transfer
  limit and to the end of what the cached FAT sectors show, when the lease's memory there
  meets the device's alignment. So give `read` and `write` aligned leases and offsets at
  whole sectors: other data moves one sector a request. A read also stops before a sector
  that only the cache has. Sectors read this way are not cached: reading them again asks
  the device again.
- After a `write` that fails with `io`, the size and the entry are as before, the bytes in
  its range may have changed, and clusters it took stay with the handle (written again
  through it, or lost until a repair).
- A write past a file's end walks its chain from the handle's position, which the last
  write left at its last cluster: appends through one handle cost the same at any
  length. A new handle, or a write before the position, walks from the first cluster.
- Format takes a power-of-two cluster size up to 128 sectors, a media byte of 0xF0 or
  0xF8 to 0xFF, and a FAT12/16 root of at least one entry (`invalid_argument`).
- The cache holds at least 4 sectors (`static_assert`), the most a step needs at the same
  time (`detail::sectors_a_step`): an allocation the FAT sectors of two entries, each of
  which may straddle two sectors on FAT12; a directory's next slot three (such an entry and
  the slot's own); every other step one entry's or one sector. A step that lacks one is run
  again after the load, and `block::slot_to_reuse` keeps the sectors it has, so four loads
  are enough whatever the volume holds. The FAT's copies are written from one slot, and
  checked one sector at a time.
- The checker needs a bitmap of `check_bitmap_words(layout)` words (a bit a cluster:
  reached), a repair `repair_bitmap_words(layout)` (a second bit: proved); both walk
  directories to depth `max_check_depth` (32). A repair walks the tree twice, and up to
  eight times more when entries share first clusters; with more than eight clusters shared
  so it changes nothing (point 8).

## Known hazards

- **A dirty volume is read-only until repaired** (guarantee 6): a composition that
  mounts for writing checks `needs_repair()` and runs `fat::repair()`. A FAT32 volume
  whose root chain runs into a free cluster (damage, not a power cut) needs it too.
- **Two sound entries that claim one cluster differently stop a repair** (`corrupt`,
  point 8). Every file stays readable and no write is taken. This library offers no way to
  go on: copy the files off and format. One of the files that collide holds another's
  bytes, and the report gives their number only, not their names, so compare the copies
  with what they should hold.
- **Two handles to one file** (or a handle to a removed file) can corrupt the volume;
  the API does not track open files.
- **Short-name generation is quadratic** in the number of similar names in a directory.
- **A caller's loop of awaits that complete at once grows the stack** in a debug build
  (above): `next()` on a cached directory completes without suspending, so code listing
  thousands of entries in one coroutine, built with GCC at `-O0`, can overflow it.

## Not supported

exFAT (a separate library, `exfat`), FAT32 FSVer other than 0.0, rename and move,
timestamps from a clock (the composition sets one date and time with `set_time()`;
access dates are not updated), case folding beyond ASCII, OEM code pages (short names
with bytes above 0x7F are shown as stored), the volume label after formatting, TRIM.

## Verification
- `fat_test`: names, boot sectors, format of each FAT type, mount refusals and the dirty
  flag, files and directories on each type (again with a four-sector cache, every
  eviction path), no space, a failing device, a read-only mount, and the checker finding
  each kind of damage.
- `fat_cache_test`: an append that needs two or four FAT sectors at once, from a cache full
  of dirty data, usual and smallest; a miss in one full of dirty FAT sectors.
- Interop with `mkfs.fat`, mtools and `fsck.fat -n`, both ways (a skip without the
  tools).
- `fat_crash_test`: a power cut at every write of a workload on FAT12 and FAT16 (every
  second on FAT32) with lost, torn and reordered writes; the volume mounts dirty, holds
  the guarantees above, and `repair()` leaves it clean. In `fat_test`: write order on a
  write-through device; each kind of damage repaired.
- `fat_run_test`: data in runs of sectors: how many requests 1 MiB takes, cached sectors
  inside a run, a request failing in the middle, buffers and limits a run does not fit,
  broken chains, and a power cut at each write showing no size before its data.
- `fat_claims_test`: whose a cluster is (point 8): the sound entry's, found before the
  damaged one or after it; two that cannot be told apart leaving the volume as it was.
- `fat_fuzz`: random volumes of each type mounted, checked, walked and written; every
  call ends, and none reaches past the volume's last sector.
- `fat_repair_fuzz`: a volume with known files, damaged as the input says and repaired:
  every file that the damage did not touch is there byte for byte. Which those are is
  tested by `fat_repair_check_test`.
- Per-test evidence and a recorded crash sweep: `tests/README.md`; mutation specs, each
  killed by the test it names: `tests/mutations.json`.

## Benchmarks

`fat_bench`: `stat` of the 64th long name in a directory, a 64 KiB overwrite and read
through a 16-sector cache, a 512-byte append to a 4 to 8 MiB file, create and remove.
2026-12-23, AMD Ryzen 9 5950X (32 hardware threads, WSL2, not pinned), linux-clang (clang
20, optimized), under the measurement lock (1-minute load 1.2 to 1.5),
`tools/bench/collect.py --runs 5`, fastest median of five, beside the version that moved
every sector through the cache:

| Benchmark | µs/op | one sector a request |
|---|---|---|
| `stat` of the 64th long name in a directory | 15.5 | 14.8 |
| 64 KiB overwrite of a file (16-sector cache) | 2.42 | 27.1 |
| 64 KiB read of a file (16-sector cache) | 2.39 | 15.0 |
| 512-byte append to a 4 to 8 MiB file (16-sector cache) | 0.39 | 0.33 |
| create and remove a file (two syncs each) | 1.26 | 1.29 |

Taking and giving back the one free cluster of 40,000 (FAT16), the longest search, takes
298 µs with the FAT in memory (same machine and day, load 0.99 to 1.00): 1.9 µs for each
of the FAT's 157 sectors. A request for one sector takes over 60 µs on the NVMe below
(8.1 ms for 128 of them), so the search is left an entry at a time.

On QEMU's NVMe (kvm-x86_64, `storage_demo_uefi`, three runs, a load of 2) 64 KiB of a file
take 112 to 138 µs to write and 83 to 97 µs to read; one request of that size takes 104 to
109 µs. One sector a request, they took 8.1 to 9.0 ms.
