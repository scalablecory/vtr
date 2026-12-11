# fat

Status: experimental (0.1.0). Decision 0051 (proposed).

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
  `fsck.fat -n` makes it (below).
- `vtr/fat/name.hpp`: UTF-8 and UTF-16, name validity, 8.3 names, numeric-tail short
  names, the long-name checksum.

Example: `examples/fat_example.cpp` (format, a directory and a long-named file, read
back, listed, checked).

Untrusted input: the volume's contents (boot sector, FATs, directories, long-name entries), fuzzed by `fat_fuzz`
Footprint gate: `fat_footprint`, `m1_footprint_uefi`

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
   in a free cluster. Never a cross-link and never a broken `.` or `..`. The volume's
   dirty flag (FAT16, FAT32) is set while mounted for writing and cleared by `unmount()`,
   so a volume that was not unmounted says so (`was_dirty()`; `fsck.fat` reports it). A
   volume found dirty at mount stays dirty after `unmount()`: it still needs a repair.

The library does not repair: running `fsck.fat -a` (or a future repair pass) after
`was_dirty()` reclaims lost clusters and fixes sizes.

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
- The cache holds at least 4 sectors (`static_assert`): an allocation needs the FAT
  sectors of two entries at once, each of which may straddle two sectors on FAT12.
- The checker needs a bitmap of `check_bitmap_words(layout)` words (one bit a cluster)
  and walks directories to depth `max_check_depth` (32).

## Known hazards

- **No repair.** A volume left dirty by a power loss stays usable, but lost clusters are
  not reclaimed and a size mismatch is not fixed until `fsck.fat` runs.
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
  a new directory with twelve entries, a truncate, a remove and an overwrite, with a
  power cut at every one of its writes on FAT12 and FAT16 (four fault seeds each) and at
  every third on FAT32, each with its own fault seed (lost, torn and reordered unflushed
  writes). After each:
  the volume mounts; no cross-link, no bad `.`/`..`; the three untouched files read back
  exactly; a file synced before the cut reads back exactly. The test prints how many
  volumes came back clean and how many with each allowed inconsistency; on 2026-12-11:
  372 cuts on FAT12 and FAT16, all mounted, 266 clean, 77 with lost clusters, 40 with
  FAT copies differing, 32 with a size mismatch, 1 with a chain into a free cluster, 2
  with orphan long names; 16 cuts on FAT32, 11 clean.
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
  written, read, truncated and removed and a directory made; every call must end. Seeds:
  `mkfs.fat` images of each type with a directory and long names.

## Benchmarks

`fat_bench`: `stat` of the 64th long name in a directory, a 64 KiB overwrite and read
through a 16-sector cache, create and remove. Not yet measured (the machine was shared
with other sessions' builds).
