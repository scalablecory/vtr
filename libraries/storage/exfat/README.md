# exfat

Status: experimental (0.1.0). Decision 0051 (proposed).

exFAT (Microsoft exFAT File System Specification, 2019), read and write, over any
`io::block_device`: a whole disk, or a partition through `block::slice`. Portable and
freestanding; no allocation.

- `vtr/exfat/exfat.hpp`: `exfat::volume<Device, CacheSectors = 8>`. `mount(device, cache,
  upcase_room, options)`, `unmount()`, `sync()`; by path (UTF-8, `/`-separated):
  `open(path, mode)` (create, exclusive, truncate, write), `mkdir`, `remove` (files and
  empty directories), `rename(from, to)` (within or across directories), `stat`; on an
  `exfat::file`: `read(file, offset, lease)` (appends to the lease), `write(file, offset,
  lease)` (writes the lease's bytes; extends, zero-filling a gap from the valid data
  length), `truncate(file, size)` (growing moves the data length only: the new bytes read
  as zeros); `list(dir)`, `next(cursor)` and `handle(entry)` for directory entries.
  `parse_boot_sector` is the sans-I/O boot-sector check.
- `vtr/exfat/format.hpp`: `exfat::format(device, scratch, options)`, mkfs: the cluster
  size by size or as asked, one FAT, the bitmap, a compressed up-case table, the root
  directory with an optional label, both boot regions with their checksums.
- `vtr/exfat/check.hpp`: `exfat::check(volume, bitmap)`, a read-only consistency check
  as `fsck.exfat -n` makes it, and `exfat::repair(volume, bitmap, report)`, the same
  walk fixing what it finds (below). A cluster reached twice is one `cross_links`,
  whether two sets share a first cluster or a chain runs into another.
- `vtr/exfat/name.hpp`: UTF-8 and UTF-16, name validity, the name hash, the set, boot
  and table checksums, and the up-case table (`upcase_map`, `upcase_reader`).

On disk: the allocation bitmap says which clusters are in use (the FAT does not); a file
whose clusters are consecutive is kept without a FAT chain (NoFatChain) and becomes a
chain, its FAT entries written, the first time it cannot grow in place. Names compare
through the volume's up-case table, held as the sorted list of the characters it changes
(mkfs.exfat's recommended table changes 874; `exfat::upcase_room` is 2,048 entries, 8
KiB). Entry sets this library writes never cross a sector boundary when they fit in one
(names up to 210 units with 512-byte sectors), so updating a file's set is one sector
write.

Example: `examples/exfat_example.cpp` (format, a directory and a long-named file, read
back, renamed, listed, checked).

Untrusted input: the volume's contents (boot regions, FAT, bitmap, up-case table, directory entry sets), fuzzed by `exfat_fuzz`
Footprint gate: `exfat_footprint`

## Files

Header-only.

- `include/vtr/exfat/exfat.hpp`: `volume<D, CacheSectors>` with its sector cache, path
  operations, `file` and `dir_cursor`; `parse_boot_sector` and `layout`; `error`,
  `timestamp`, `mount_options` and `volume_stats`.
- `include/vtr/exfat/name.hpp`: UTF-8 and UTF-16 conversion, name validity, the name
  hash, the entry-set, boot-region and up-case table checksums, and the up-case table
  (`upcase_map`, `upcase_reader`).
- `include/vtr/exfat/format.hpp`: `format`: FAT, allocation bitmap, compressed up-case
  table, root directory, then the backup and main boot regions.
- `include/vtr/exfat/check.hpp`: `check` and `repair`: both boot regions' checksums,
  every directory and file's clusters, and the allocation bitmap against what was found.

## Crash consistency

exFAT has no journal; what this library guarantees after a power loss, with a device
that keeps the decision 0051 contract (flushed and FUA writes survive; unflushed ones may
be lost, torn or reordered):

1. **Order.** Dirty sectors are written by `sync()` in three groups, each followed by a
   device flush: file data and the sectors of clusters allocated since the last sync (a
   new directory's zeroed cluster included), then the allocation bitmap and the FAT,
   then directory sectors. A dirty bitmap, FAT or directory sector the cache must evict
   makes a full `sync()` first; dirty data evicted between syncs is flushed before the
   next bitmap write. So a cluster is marked in the bitmap, and a chain linked, before
   any durable entry set names it.
2. **remove and shrinking truncate** make the entry set's change durable (a `sync()`)
   before any cluster is freed in the bitmap, so a cluster is never named by a durable
   entry set and reused at once.
3. **rename** writes the new entry set and makes it durable (a `sync()`) before deleting
   the old one, then syncs the deletion: a power cut during the call leaves the old name,
   the new one, or both (two entry sets naming one chain: the checker reports a
   cross-link), never neither; a rename that
   returned is durable. **A directory that grows** (a new cluster) needs a new length in
   its own entry set; updated in place, a torn sector would invalidate the set and lose
   the directory with everything below it. So the set is copied with the new length into
   free entries of the parent, the copy synced, the old set deleted and synced (two
   syncs per growth): a cut leaves the old length (the entries being added in the new
   cluster unseen), the new one, or both (a cross-link, as for rename). Where the parent has no free
   entries without growing itself (and is not the root), the set is updated in place.
4. **What a completed `sync()` or `unmount()` wrote stays**, unless that file or
   directory entry is changed again and power fails during the change (point 6).
5. **Files and directories not changed since the last completed sync are never
   damaged**: a torn sector holds bytes of its old or new contents, and the entry sets
   of other files are the same in both.
6. After a power loss the volume mounts, and the checker (and `fsck.exfat`) may find
   only: lost clusters (marked in the bitmap, named by no entry set); and, for a file or
   directory being created, written, truncated, renamed or removed when power failed, a
   data length that disagrees with its chain, an entry set whose checksum fails (a torn
   directory sector, or a set across two sectors of which one landed: the set is then
   not listed, its file is gone and its clusters are lost), or secondary entries left
   without their file entry (a removal that landed in part); and point 3's two sets
   naming one chain, which is the only cross-link a power cut leaves. Never a cluster in
   use that the bitmap calls free, never a chain
   into a cluster out of range, and never a damaged boot region: VolumeDirty, the one
   field written after format, is outside the boot checksum, and a torn boot sector
   holds the old or new flag. VolumeDirty is set while mounted for writing (written and
   flushed at mount) and cleared by `unmount()`, so a volume that was not unmounted says
   so (`was_dirty()`).
7. **A volume found dirty is not written until it is repaired.** Point 3's two names
   for one file are one `remove` away from a cross-link: removing either name frees
   clusters the other still names, and the next file takes them (review P12S-2). So a
   writable mount of a dirty volume sets `needs_repair()`, and every write (`open` with
   create or truncate, `write`, `truncate`, `mkdir`, `remove`, `rename`) fails with
   `needs_repair` until `exfat::repair()` succeeds; reads work throughout. Repair walks
   the tree as the checker does: of two entry sets reaching one cluster, the one found
   second in the walk (depth first, in directory order) is deleted whole, so the file
   keeps exactly one name (which one is not chosen: an application that renamed it
   looks for both); broken entry sets and orphan secondary entries are deleted; a chain
   ending early is cut, a length the chain cannot hold or a NameHash that is wrong is
   rewritten (with the set checksum); clusters in use are marked in the bitmap; the
   entry changes are synced before lost clusters are freed, so a cut during repair
   never leaves a freed cluster named. Then the volume takes writes, and `unmount()`
   clears VolumeDirty. Repair refuses (`corrupt`, `unsupported`) a volume whose bitmap,
   up-case table or root chain is broken, or whose tree is deeper than
   `max_check_depth`: it stays readable and refuses writes. The sweeps below check,
   after every cut, that repair leaves a clean volume and that writes after it (the
   other name and two files removed, a file that reuses what they freed) keep it so.
   A clean volume whose bitmap calls a cluster of the bitmap, the up-case table or the
   root free (damage, not a power cut) needs repair as well, so the allocator never
   hands one out.

## Ownership, cancellation, allocation

The volume owns its sector cache and up-case room (the caller's spans, which must outlive
the volume) and lends one sector at a time to the device, awaiting each request; file
data moves between the cache and the caller's leases. Operations are not cancellable,
must not run concurrently on one volume (there is no lock), and each must finish before
the volume is destroyed. An `exfat::file` is a plain value (first cluster, cluster
count, lengths, the positions of its entry set): two handles writing one file, a handle
kept across `remove` or `rename` of its file, or a directory handle kept while that
directory grows, are not supported (the volume cannot see them). `open` with `write =
false` gives a handle whose writes fail with `read_only`. No allocation; coroutine frames
come from the default pool (the deepest chain is a create in a growing directory:
`open`, `create_entry`, `grow`, `extend`, `attach`, `fat_put`, `load`, `sector`,
`victim`, `sync`, `write_back`, the device's awaiter; `search` holds a 608-byte set, a
512-byte UTF-16 name and an entry of about 1 KiB).

## Limits

- Sector size: the device's block size, 512 to 4096 bytes; clusters up to 32 MiB.
- One FAT is used (with two, the active one; TexFAT is not supported); files up to 2^62
  bytes; names up to 255 UTF-16 units; paths of any length (no `.` or `..` components:
  `invalid_name`); directories up to 256 MiB (6.2.1).
- The cache holds at least 4 sectors (`static_assert`): an entry set spans up to three.
- The up-case table needs room for its mappings (`unsupported` when it does not fit).
- The checker needs a bitmap of `check_bitmap_words(layout)` words (two bits a cluster:
  reached, and first cluster of an entry) and walks directories to depth
  `max_check_depth` (32).
- Allocation scans the bitmap from a hint, a bit at a time: a nearly full large volume
  makes it slow.

## Known hazards

- **A dirty volume is read-only until repaired** (point 7): a composition that mounts
  for writing checks `needs_repair()` and runs `exfat::repair()`. After a cut mid-rename
  the file keeps one of its names, either one.
- **A torn directory sector loses the entry set being changed in it** (point 6): the
  file whose length was being updated is not listed afterwards. exFAT's set checksum
  makes any partial set invalid; FAT, without one, keeps such an entry with a mixed size.
  A directory's set is copied rather than updated (point 3), except when its parent is
  full and not the root: then a torn sector during that one update loses the directory
  until repair.
- **Two handles to one file** (or a handle to a removed or renamed file) can corrupt the
  volume; the API does not track open files.
- **A caller's loop of awaits that complete at once grows the stack** in a debug build:
  `next()` on a cached directory completes without suspending, so code listing thousands
  of entries in one coroutine, built with GCC at `-O0`, can overflow it.

## Not supported

TexFAT (the second FAT and bitmap are not kept), the volume GUID and other benign entries
(kept as found, skipped), vendor extension and allocation entries (a set holding them is
read, and its clusters are not counted by the checker), timestamps from a clock (the
composition sets one with `set_time()`; access times are not updated; 10 ms and UTC
offset fields are written as zero), PercentInUse (left as found; `format` writes 0xFF,
"not available"), the volume label after formatting, rename replacing an existing name,
TRIM, repair.

## Verification

- `exfat_test`: names (UTF-8 and UTF-16 both ways, malformed input, valid names), the
  name hash, the set and boot checksums and the fields they skip; the up-case table
  (decompressed across a split, the mappings, overflow); boot sectors with each field out
  of range refused; format at two sizes and with 4 KiB sectors, mounted clean with the
  label; mount refusals (not exFAT, a second mount, an up-case table with a bad checksum,
  too little up-case room); a damaged main boot region mounted from the backup (nothing
  written into the main one) and both damaged refused; VolumeDirty set while mounted,
  cleared by unmount, kept once found; files (long names, case-insensitive lookup in
  ASCII and Latin-1, reads at offsets, overwrite, append, a zero-filled gap, truncate
  down, to a cluster boundary, up past the valid data length and to zero, open modes,
  invalid and 255-unit names, remove giving the clusters back) with 512-byte and 4 KiB
  clusters, again with a four-sector cache; a file growing in place when the next
  cluster is free (even with the allocator's next pick elsewhere); contiguous files
  becoming chains when interleaved, a chain truncated in the middle; sets within one
  sector; directories (nesting, growth past a cluster, the root growing, listing,
  `not_empty`, `not_dir`, `is_dir`); a directory growing when its parent has no room for
  a copy of its set (updated in place); rename (same directory, a change of case, across directories with a
  directory's contents, onto an existing name, into itself); no space leaving the volume
  unchanged (the conversion to a chain undone); a failing device and a read-only mount;
  the checker finding a lost cluster, a cluster in use marked free, a bad set checksum, a
  bad name hash, a cross-link, two entries for one file (a cross-link too: P12S-3), a
  chain longer than the length, a chain out of range, a valid data length past the
  length, orphan secondary entries; a chain loop read without a hang, a contiguous file
  running off the volume read as `corrupt`; three flushes per sync.
- Interop (a skip without exfatprogs): images made by `mkfs.exfat` (8 MiB with a label,
  512-byte clusters with a volume GUID entry, 40 MiB with 1 KiB clusters) mounted with
  their full up-case table (874 mappings, checked), checked clean, then written by this
  library (Greek and Cyrillic names compared through their table, a directory, a chain,
  a gap, a grown file, a rename, the root grown, a remove) and checked by
  `fsck.exfat -n` (clean, exit 0) and mounted again; this library's format (three
  variants) checked by `fsck.exfat -n`.
- Crash consistency (`exfat_test`, the guarantees above): a workload of creates, appends
  (a file growing in place, then as a chain), a new directory with twelve entries, a
  truncate, a remove, an overwrite and a rename across directories, with a power cut at
  every one of its writes with 512-byte clusters (a four-sector cache, three fault draws
  each, and a sixteen-sector one, two), and at every second with 4 KiB clusters (lost,
  torn and reordered unflushed writes). After each: the volume mounts, found dirty and
  refusing writes; at most one cross-link, and then two sets naming one chain (both
  names of the renamed file, or a growing directory's two sets); no cluster in use
  marked free, no bad chain, no bad boot region; the three untouched files read back
  exactly; a file synced before the cut reads back exactly. Then `repair()`: clean,
  never both names, every file the workload touched absent or holding bytes of one of
  its versions; then the other name and two files removed and a file written into what
  they freed: clean, every file intact. `VTR_CRASH_DRAWS=16` multiplies the draws for a
  soak. On 2026-12-11: 329 cuts with 512-byte clusters, all mounted, 153 clean, 161 with
  lost clusters, 37 with a length mismatch, 6 with a bad entry set, 23 with two sets
  naming one chain (4 of them the renamed file), 176 changed by repair; 59 cuts with
  4 KiB clusters, 16 clean, 43 with lost clusters. The sweep found that a directory's set updated in place loses the directory
  when its sector tears (a synced file below it vanished); the copy of point 3 followed.
  A rename cut at every write, eight seeds each: the file keeps at least one name with
  its bytes; a cross-link only when both names remain; repaired, the file has one name,
  and removing the other and writing a new file into what that freed (the review's
  P12S-2 repro) leaves it intact. A system cluster the bitmap calls free makes the
  mount need repair; a read past 2^32 clusters is `corrupt`.
- Write order, on a write-through device cut at every write (a write is durable when
  issued, so the cut shows the issue order), on a volume whose only free clusters hold
  old bytes that look like file entries: a directory grown into such a cluster never
  lists them (nor names a chain or a cluster the FAT and bitmap do not yet hold), and a
  file removed or truncated to 0 never names the bytes of the new file that reuses its
  clusters in the same sync.
- Mutations (`tools/mutate.py`, 2026-12-11): 17 of 17 killed: the sync group order
  (data, alloc, dir); the sync before remove and before a shrinking truncate free
  clusters; a growing directory's set copied, not updated in place; the in-place update
  when the parent has no free run; unmount clearing VolumeDirty; the boot checksum
  skipping VolumeFlags; update_entry resealing the set checksum; the conversion linking
  the last contiguous cluster to the new one; a contiguous file growing in place; bytes
  past the valid data length read as zeros; sets within one sector; end markers left
  behind made unused entries; a failed grow giving its clusters back; a truncated chain
  ending at its new last cluster; the checker counting lost clusters. (Telling
  duplicates from cross-links was dropped: the two are one hazard, P12S-3.)
- Freestanding: a translation unit instantiating `volume`, `format` and `check` over
  `block::memory_device`, compiled with `-ffreestanding -fno-exceptions -fno-rtti` by
  g++-14 and clang++-20, needs only `memcpy`, `memset`, `memcmp`, `memmove` and `strlen`
  from the C library, plus the platform's panic handler and coroutine-frame allocator
  (no `memchr`, `std::terminate` or `__throw_*`). It is not yet linked into a bootable
  image (the storage demo uses `fat`).
- `exfat_fuzz`: random volumes on 1 MiB and 2 MiB disks (the first input byte picks),
  mounted, checked, walked, every file read, then a file created, written, read,
  truncated, grown, renamed and removed and a directory made; every call must end. Seeds:
  `mkfs.exfat` images and this library's, with files.

## Benchmarks

`exfat_bench`: `stat` of the 64th long name in a directory, a 64 KiB overwrite and read
through a 16-sector cache, create and remove. Not yet measured (the machine was shared
with other sessions' builds).
