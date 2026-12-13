# fat

Status: experimental (0.1.0). Decision 0051.

FAT12, FAT16 and FAT32 with long file names (Microsoft FAT specification, 2005-08-30),
read and write, over any `io::block_device`: a whole disk, or a partition through
`block::slice`. Portable and freestanding; no allocation.

- `vtr/fat/fat.hpp`: `fat::volume<Device, CacheSectors = 8>`. `mount(device, cache,
  options)`, `unmount()`, `sync()`; by path (UTF-8, `/`-separated): `open(path, mode)`
  (create, exclusive, truncate, write), `mkdir`, `remove` (files and empty directories),
  `stat`; on a `fat::file`: `read(file, offset, lease)` (appends to the lease),
  `write(file, offset, lease)` (writes the lease's bytes; extends, zero-filling a gap),
  `truncate(file, size)`; `list(dir)` and `next(cursor)` for directory entries.
  `parse_boot_sector` is the sans-I/O boot-sector check.
- `vtr/fat/format.hpp`: `fat::format(device, scratch, options)`, mkfs: the type by
  size or as asked, the smallest cluster that fits the type, two FATs, an optional
  label; FAT32 with FSInfo and a backup boot sector.
- `vtr/fat/check.hpp`: `fat::check(volume, bitmap)`, a read-only consistency check as
  `fsck.fat -n` makes it, and `fat::repair(volume, bitmap, report)`, the same walk fixing
  what it finds (below).
- `vtr/fat/name.hpp`: UTF-8 and UTF-16, name validity, 8.3 names, numeric-tail short
  names, the long-name checksum.

Example: `examples/fat_example.cpp` (format, a directory and a long-named file, read
back, listed, checked).

Untrusted input: the volume's contents (boot sector, FATs, directories, long-name entries), fuzzed by `fat_fuzz`
Footprint gate: `fat_footprint`, `m1_footprint_uefi`

## Files

Header-only.

- `include/vtr/fat/fat.hpp`: `volume<D, CacheSectors>` with its sector cache, path
  operations, `file` and `dir_cursor`; `parse_boot_sector` and `layout`; `error`,
  `mount_options` and `volume_stats`.
- `include/vtr/fat/name.hpp`: 8.3 and long names: UTF-8 and UTF-16 conversion, case
  folding, validity, numeric-tail short names and the short-name checksum.
- `include/vtr/fat/format.hpp`: `format`: boot sector, FSInfo and backup for FAT32,
  zeroed FATs and an empty root.
- `include/vtr/fat/check.hpp`: `check` and `repair`, the read-only consistency check
  and the repair of a mounted volume, over a caller-supplied cluster bitmap.

## Crash consistency

FAT has no journal; what this library guarantees after a power loss, with a device that
keeps the decision 0051 contract (flushed and FUA writes survive; unflushed ones may be
lost, torn or reordered):

1. **Order.** Dirty sectors are written by `sync()` in three groups, each followed by a
   device flush: file data and the sectors of clusters allocated since the last sync (a
   new directory's first cluster included), then the FATs (every copy) and FSInfo, then
   directory sectors. A dirty FAT or directory sector the cache must evict makes a full
   `sync()` first; dirty data evicted between syncs is flushed before the next FAT write.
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

## Ownership, cancellation, allocation

The volume owns its sector cache (the caller's span, which must outlive the volume) and
lends one sector at a time to the device, awaiting each request; file data moves between
the cache and the caller's leases. Operations are not cancellable, must not run
concurrently on one volume (there is no lock), and each must finish before the volume is
destroyed. A `fat::file` is a plain value (first cluster, size, entry position): two
handles writing one file, or a handle kept across `remove` of its file, are not
supported (the volume cannot see them). `open` with `write = false` gives a handle whose
writes fail with `read_only`. No allocation; coroutine frames come from the default pool
(the deepest chain is a path lookup: `open`, `walk_to_parent`, `find`, `search`, `load`,
`sector`, `victim`, `sync`, `write_back`, the device's awaiter; `search` holds a 512-byte
UTF-16 name and a scan state with another).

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
- A write past a file's end walks its chain from the handle's position, which the last
  write left at its last cluster: appends through one handle cost the same at any
  length. A new handle, or a write before the position, walks from the first cluster.
- Format takes a power-of-two cluster size up to 128 sectors, a media byte of 0xF0 or
  0xF8 to 0xFF, and a FAT12/16 root of at least one entry (`invalid_argument`).
- The cache holds at least 4 sectors (`static_assert`): an allocation needs the FAT
  sectors of two entries at once, each of which may straddle two sectors on FAT12.
- The checker needs a bitmap of `check_bitmap_words(layout)` words (one bit a cluster)
  and walks directories to depth `max_check_depth` (32).

## Known hazards

- **A dirty volume is read-only until repaired** (guarantee 6): a composition that
  mounts for writing checks `needs_repair()` and runs `fat::repair()`. A FAT32 volume
  whose root chain runs into a free cluster (damage, not a power cut) needs it too.
- **Two handles to one file** (or a handle to a removed file) can corrupt the volume;
  the API does not track open files.
- **Short-name generation is quadratic** in the number of similar names in a directory.
- **A caller's loop of awaits that complete at once grows the stack** in a debug build
  (above): `next()` on a cached directory completes without suspending, so code listing
  thousands of entries in one coroutine, built with GCC at `-O0`, can overflow it.

## Not supported

exFAT (a separate library, open), FAT32 FSVer other than 0.0, rename and move,
timestamps from a clock (the composition sets one date and time with `set_time()`;
access dates are not updated), case folding beyond ASCII, OEM code pages (short names
with bytes above 0x7F are shown as stored), the volume label after formatting, TRIM.

## Verification
Mutation specs: `tests/mutations.json` (`tools/mutate.py --spec`; the sector bound).

- `fat_test`: names (UTF-8 and UTF-16 both ways, malformed input, valid names, exact 8.3
  names, basis names, numeric tails, the checksum); boot sectors with each field out of
  range refused; format by size for FAT12, FAT16 and FAT32, mounted clean; mount refusals
  and I/O errors; the dirty flag set while mounted and cleared by unmount; files
  (long and short names, case-insensitive lookup, reads at offsets, overwrite, append, a
  zero-filled gap, truncate down, to a cluster boundary, up and to zero, open modes,
  remove giving the clusters back) on each FAT type, again with a four-sector cache (every
  eviction path); FAT12 entries across a sector boundary; directories (nesting, growth
  past a cluster, listing, `not_empty`, `not_dir`, `is_dir`); unique short names and a
  full fixed root; no space leaving the volume unchanged; a failing device and a
  read-only mount; the checker finding a lost cluster, differing FAT copies, a
  cross-link, a chain into a free cluster, a size mismatch, orphan and mis-summed long
  names, a wrong `..` and a directory loop; reads of a corrupt volume ending with
  `corrupt`; three flushes per sync.
- Interop (a skip without the tools): images made by `mkfs.fat` (FAT12, FAT16, FAT32)
  with a directory and a long-named file written by mtools, read and checked by this
  library; files and a directory written by it, then `fsck.fat -n` clean and `mtype`
  reading them; this library's format checked by `fsck.fat -n`.
- Crash consistency (`fat_test`, the guarantees above): a workload of creates, appends,
  a new directory with twelve entries, a truncate, a remove and an overwrite, from a
  volume whose FAT copies already differ, with a power cut at every one of its writes on
  FAT12 (a four-sector cache, which syncs in the middle of operations) and FAT16 (a
  sixteen-sector one), three fault draws each, and at every second on FAT32 with FSInfo
  (lost, torn and reordered unflushed writes). After each: the volume mounts, found
  dirty and refusing writes; no cross-link, no bad `.`/`..`; the three untouched files
  read back exactly; a file synced before the cut reads back exactly. Then `repair()`:
  the checker finds the volume clean, every file the workload touched holds bytes of
  one of its versions, and writes after it (two removes, a file reusing what they
  freed, a new entry) leave it clean with every file intact. `VTR_CRASH_DRAWS=16`
  multiplies the draws for a soak. On 2026-12-11: 309 cuts on FAT12 and FAT16, all
  mounted, 143 clean, 131 with lost clusters, 50 with FAT copies differing, 28 with a
  size mismatch, 7 with orphan long names, 166 changed by repair; 27 cuts on FAT32, 16
  clean, 2 with FSInfo stale.
- Repair (`fat_test`): each kind of damage the checker finds, repaired and clean from a
  new mount; a chain into a free cluster cut before a new file takes every free
  cluster and the file grows (the review's P12S-2 shape); writes refused until then; a
  FAT32 root chain into a free cluster; truncate of a looping chain refused; a looping
  chain under a size past the volume ending in `corrupt` for reads and writes; 200
  appends at 3200 clusters costing 4 sector reads, as at the start (1).
- Write order, on a write-through device cut at every write (a write is durable when
  issued, so the cut shows the issue order), on a volume whose only free clusters hold
  old nonzero bytes: a directory grown into such a cluster never lists them, and a file
  removed or truncated to 0 never names the bytes of the new file that reuses its
  clusters in the same sync.
- Mutations (all killed; `tools/mutate.py`): the sync group order, writing every FAT
  copy, keeping a cached FAT copy current, the FAT12 odd-entry nibble, giving back
  clusters on `no_space`, clearing the dirty flag, the sync before `remove` and before a
  shrinking `truncate` frees clusters, the long-name checksum, and in the checker the
  lost-cluster count and the `..` cluster. The group order and the two syncs survived
  the crash sweep (its fresh volume's free clusters are zero) until the write-order
  tests were added.
- `fat_fuzz`: random volumes on disks sized for FAT12, FAT16 and FAT32 (the first
  input byte picks), mounted, checked, walked, every file read, then a file created,
  written, read, truncated and removed and a directory made; every call must end, and no
  request may reach past the volume's last sector (`tests/fenced_device.hpp`). Seeds:
  `mkfs.fat` images of each type with a directory and long names, and
  `fuzz/corpus/fat12_short_volume` (a volume 200 sectors long on the 256-block disk, the first
  file's chain one cluster past the end).
- The volume's bounds (phase 13h A5): "a handle naming a sector past the volume is
  refused" (a `file` whose entry names the sector after the volume: the write is
  `corrupt`, the disk after it untouched) and "chains and entries out of range never
  reach past the volume" (three damages on a disk with a fenced tail). Every LBA the
  volume computes comes from a layout `parse_boot_sector` bounds, so the second holds
  without `sector()`'s check too; the first fails without it.

## Benchmarks

`fat_bench`: `stat` of the 64th long name in a directory, a 64 KiB overwrite and read
through a 16-sector cache, a 512-byte append to a 4 to 8 MiB file, create and remove.
Not yet measured (the machine was shared
with other sessions' builds).
