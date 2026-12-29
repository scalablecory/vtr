# exfat

Status: experimental (0.1.0). Decision 0051.

Names: target `vtr::exfat`, include `<vtr/exfat/...>`, namespace `vtr::exfat`.

exFAT (Microsoft exFAT File System Specification, 2019), read and write, over any
`io::block_device`: a whole disk, or a partition through `block::slice`. Portable and
freestanding; it allocates only its coroutine frames. It is not FAT, which cards of up to
32 GB usually have (`fat`). [USAGE.md](USAGE.md) shows it in use.

- Files and directories by UTF-8 path: open (create, exclusive, truncate), read, write
  (extending, zero-filling a gap from the valid data length), truncate (growing moves
  the data length only), mkdir, remove, rename (within or across directories), stat,
  list. The free space (`free_bytes`), counted in the bitmap.
- mkfs: one FAT, the bitmap, the up-case table that the specification recommends, an
  optional label, both boot regions with their checksums.
- A read-only consistency check as `fsck.exfat -n` makes it, and a repair (below). A
  cluster reached twice is one `cross_links`, whether two sets share a first cluster or
  a chain runs into another.
- `exfat::drive`, which finds, mounts and repairs the volume of a card by itself, for a
  program that keeps a few files there. The library [`drive`](../drive/README.md) has its
  contract.

API: `vtr/exfat/drive.hpp` (`exfat::drive`), `vtr/exfat/exfat.hpp` (`exfat::volume`,
`parse_boot_sector`), `vtr/exfat/format.hpp` (`exfat::format`), `vtr/exfat/check.hpp` (`exfat::check`,
`exfat::repair`), `vtr/exfat/name.hpp` (names, the name hash, the checksums, the up-case
table: `upcase_map`, `upcase_reader`); each header's comments give the contracts.

On disk: the allocation bitmap says which clusters are in use (the FAT does not); a file
whose clusters are consecutive is kept without a FAT chain (NoFatChain) and becomes a
chain, its FAT entries written, the first time it cannot grow in place. Names compare
through the volume's up-case table, held as the sorted list of the characters it changes
(mkfs.exfat's recommended table changes 874; `exfat::upcase_room` is 2,048 entries, 8
KiB). Entry sets this library writes never cross a sector boundary when they fit in one
(names up to 210 units with 512-byte sectors), so updating a file's set is one sector
write.

Untrusted input: the volume's contents (boot regions, FAT, bitmap, up-case table, directory entry sets), fuzzed by `exfat_fuzz` and `exfat_repair_fuzz`.
Footprint gate: `exfat_footprint`.

## Files

Header-only.

- `include/vtr/exfat/exfat.hpp`: `volume<D, CacheSectors>` with its sector cache, path
  operations, `file` and `dir_cursor`; `parse_boot_sector` and `layout`; `timestamp`,
  `calendar_time`, `mount_options` and `volume_stats`.
- `include/vtr/exfat/error.hpp`: `error`, a text for each (`describe`), and `result`.
- `include/vtr/exfat/detail/exfat_impl.hpp`: the bodies of `parse_boot_sector`, mount,
  sync, the path and the file operations.
- `include/vtr/exfat/detail/exfat_table_impl.hpp`: the bodies of the sector cache, the
  boot region, the FAT, the bitmap, allocation and the chain walks.
- `include/vtr/exfat/detail/exfat_dir_impl.hpp`: the bodies of the writes and the entry
  sets.
- `include/vtr/exfat/detail/scan.hpp`: the volume's directory scans
  (`read_system_entries`, `finish_set`, `scan_step`): the root's system entries, entry
  sets decoded, broken sets, entries outside a set and misplaced primaries classified,
  and a lookup's early rejection of other names' sets (`may_be_wanted`).
- `include/vtr/exfat/detail/bitmap.hpp`: the search for a clear bit in one sector of the
  allocation bitmap, and the count of them, 64 clusters at a time.
- `include/vtr/exfat/detail/check_impl.hpp`: the checker's passes over the volume, and its
  marking, cutting and rewriting of one set.
- `include/vtr/exfat/detail/check_scan.hpp`: `checker::scan`, the checker's walk of one
  directory.
- `include/vtr/exfat/detail/check_claims.hpp`: which of two entry sets keeps a cluster
  both claim.
- `include/vtr/exfat/detail/check_torn.hpp`: entry sets whose checksum alone is wrong,
  brought back.
- `include/vtr/exfat/name.hpp`: UTF-8 and UTF-16 conversion, name validity, the name
  hash, the entry-set, boot-region and up-case table checksums, and the up-case table
  (`upcase_map`, `upcase_reader`).
- `include/vtr/exfat/format.hpp`: `format`: FAT, allocation bitmap, compressed up-case
  table, root directory, then the backup and main boot regions.
- `include/vtr/exfat/check.hpp`: `check` and `repair`: both boot regions' checksums,
  every directory and file's clusters, and the allocation bitmap against what was found.
- `include/vtr/exfat/drive.hpp`: `drive`, and `drive_system`, exFAT as the library `drive`
  wants a file system to be.

## Ownership, cancellation, allocation

### Crash consistency

exFAT has no journal; what this library guarantees after a power loss, with a device
that keeps the decision 0051 contract (flushed and FUA writes survive; unflushed ones may
be lost, torn or reordered):

1. **Order.** Dirty sectors are written by `sync()` in three groups, each followed by a
   device flush: file data and the sectors of clusters allocated since the last sync (a
   new directory's zeroed cluster included), then the allocation bitmap and the FAT,
   then directory sectors. A dirty bitmap, FAT or directory sector the cache must evict
   makes a full `sync()` first. Data that reached the device between syncs (evicted from
   the cache, or written there directly by `write`) is flushed before the next bitmap
   write. So a cluster is marked in the bitmap, and a chain linked, before
   any durable entry set names it.
2. **remove and shrinking truncate** make the entry set's change durable (a `sync()`)
   before any cluster is freed in the bitmap, so a cluster is never named by a durable
   entry set and reused at once.
3. **rename** writes the new entry set and makes it durable (a `sync()`) before deleting
   the old one, then syncs the deletion: a power cut during the call leaves the old name,
   the new one, or both (two entry sets naming one chain: the checker reports a
   cross-link), never neither; a rename that returned is durable. **A directory that
   grows** (a new cluster) needs a new length in its own entry set; updated in place, a
   torn sector would invalidate the set and lose the directory with everything below it.
   So the set is copied with the new length into free entries of the parent, the copy
   synced, the old set deleted and synced (two syncs per growth): a cut leaves the old
   length (the entries being added in the new cluster unseen), the new one, or both (a
   cross-link, as for rename). Where the parent has no free entries without growing itself
   (and is not the root), the set is updated in place.
   **An operation that fails between the two sets** (a device error, or a coroutine frame
   that the pool refuses) takes the new one back while it is in the cache alone. From the
   first request that may have written it until the last sync has succeeded, a failure sets
   `needs_repair()` instead: point 7 then holds without a power cut and without a remount.
4. **What a completed `sync()` or `unmount()` wrote stays**, unless that file or
   directory entry is changed again and power fails during the change (point 6).
5. **Files and directories not changed since the last completed sync are never
   damaged**: a torn sector holds bytes of its old or new contents, and the entry sets
   of other files are the same in both.
6. After a power loss the volume mounts, and the checker (and `fsck.exfat`) may find only:
   lost clusters (marked in the bitmap, named by no entry set); and, for a file or
   directory being created, written, truncated, renamed or removed when power failed, a
   data length that disagrees with its chain, an entry set whose checksum fails (a torn
   directory sector, or a set across two sectors of which one landed: the set is then not
   listed, and looking its name up fails with `corrupt`; point 9 says what a repair makes
   of it), or secondary entries left without their file entry (a removal that landed in
   part); and point 3's two sets naming one chain, which is the only cross-link a power
   cut leaves; and a link torn between its bytes behind the last cluster of a file that
   was growing, which costs the file nothing. Never a cluster in use that the bitmap calls
   free, and never a boot region with a wrong checksum: VolumeDirty and PercentInUse, the
   fields written after format, are outside it, and a torn boot sector holds the old or
   new flag (one that cannot be read at all: point 14). VolumeDirty is set while mounted
   for writing (written and flushed at mount) and cleared by `unmount()`, so a volume that
   was not unmounted says so (`was_dirty()`).
7. **A volume found dirty is not written until it is repaired.** Point 3's two names for
   one file are one `remove` away from a cross-link: removing either name frees clusters
   the other still names, and the next file takes them. So a writable mount of a dirty
   volume sets `needs_repair()`, and every write (`open` with create or truncate, `write`,
   `truncate`, `mkdir`, `remove`, `rename`) fails with `needs_repair` until
   `exfat::repair()` succeeds; reads work throughout. Repair walks the tree as the checker
   does: of two entry sets that name one file (the same first cluster, lengths and flags,
   or two directories of one name in one directory with one first cluster, whatever their
   lengths: point 3's growth), the one found second in the walk (depth
   first, in directory order) is deleted whole, so the file keeps exactly one name (which
   one is not chosen: an application that renamed it looks for both); of two files that
   claim one cluster, the one that does not prove it is cut (below); a torn entry set is
   brought back (point 9), and other broken sets and orphan secondary entries are deleted;
   a chain ending early is cut, a length the
   chain cannot hold or a NameHash that is wrong is rewritten (with the set checksum); a
   length of more clusters than the volume has is cut to the chain, or to the valid data
   length of a file without one, and the file stays; clusters in use are marked in the
   bitmap; the entry changes are synced before lost clusters are freed, so a cut during
   repair never leaves a freed cluster named. Then the volume takes writes, and
   `unmount()` clears VolumeDirty. Repair refuses (`corrupt`, `unsupported`) a volume
   whose bitmap, up-case table or root chain is broken, or whose tree is deeper than
   `max_check_depth`: it stays readable and refuses writes. The sweeps below check, after
   every cut, that repair leaves a clean volume and that writes after it (the other name
   and two files removed, a file that reuses what they freed) keep it so. A clean volume
   whose bitmap calls a cluster of the bitmap, the up-case table or the root free (damage,
   not a power cut) needs repair as well, so the allocator never hands one out; its mount
   writes nothing, not even VolumeDirty.
8. **Repair decides whose a cluster is before it changes anything.** A power cut leaves no
   two files on one cluster; damage does. A file proves a cluster when the cluster lies
   within its valid data length, the bitmap marks every cluster it claims, and its lengths
   are possible and those of its chain. A file that does not prove a cluster another one
   claims is cut before it (deleted, when that is its first), so a wrong length costs the
   files it runs into nothing. When both prove it, or neither does, repair changes nothing
   and fails with `corrupt`, and `repair_report::undecided` counts such clusters. The
   bitmap, the up-case table and the root keep theirs against any file. A repair that
   fails leaves the volume refusing writes and marked dirty, also one mounted clean.
9. **Repair brings back a file whose entry set was torn, with every synced byte and an end
   that is not sure.** An update changes a set's lengths, first cluster, flags, times and
   checksum, never its name, so a set whose entries, name and NameHash are right and whose
   checksum is wrong is taken for a torn one. Its two lengths may mix old bytes and new;
   the larger is never less than what was synced (`detail/check_torn.hpp` says why, and no
   sweep found one that was), and is the length the file gets, with the clusters that the
   bitmap marks and no other set has: along its chain or, without one, those that follow
   its first. A chain of more clusters than that is kept whole, and the length is then its
   end. The length can be too long: what follows the synced bytes is an append that was
   not synced, or whatever its clusters held before. It never takes a cluster from another
   file. A set whose first cluster is free, out of range or another file's is deleted, and
   what it had is lost. Each is counted (`repair_report::recovered`, `notes`) and gets a
   `repair_note` with its name, the length found and the one given; damage of another kind
   in the same fields looks alike and is treated alike, and then the length found may be
   too short. **What an application does:** it gives its records a length and a checksum
   of their own, reads a recovered file up to the first record that is not whole, and
   truncates it there. A torn directory comes back too, before the files, with the
   clusters that hold its entries.
10. **A set behind a directory's end stays unseen.** A cut can write a directory's later
    sector and not the one before it, whose end mark then hides the later one's sets. When
    a new set takes the end mark, the entry behind it becomes the end first, durably (a
    sync, only where something stands there).
11. **`format` cut short** leaves the old volume whole, no volume, or the new one: both
    old boot sectors lose their signature before anything else is written, and the new
    boot regions are written when all they describe is durable. An old FAT volume is left
    whole or without a boot sector. Until the end the first sector has a mark in bytes 120
    to 509 and no signature, so that a drive knows a format that was not finished. A cut
    within the first write can leave a part of that mark in the old volume's start
    program, and its fields and files as they were (decision 0267).

12. **A `sync()` that succeeds is true, whatever failed before it** (decision 0241). After
    a flush that failed, every sector that the cache still has is written again, data
    first. The call fails with `io`, and the next `sync()` is a full try. File data that
    had left the cache (runs, evicted sectors) cannot be written again: then every change,
    `sync()` and `unmount()` fail with `writes_lost`, and nothing more is written, until
    `abandon()` and a new mount, which asks for a repair. Reads go on. A device whose
    completed writes last without a flush (`volatile_cache` false) loses nothing.
13. **The disk says dirty while the volume takes writes.** An `unmount()` that fails at
    its last step, clearing VolumeDirty, leaves everything safe and the volume
    `read_only`: unmount again, or `abandon()`. A repair writes and flushes VolumeDirty
    before it changes anything, unless its mount has.
14. **A volume that writes never reads from a copy, and a volume that reads from a copy
    never writes.** Many drives give no torn sector back at all, but fail its reads until
    it is written again, and VolumeDirty is written into sector 0 at each mount and
    unmount. exFAT has a second boot region (sectors 12 to 23) and no copy of anything
    else. What it speaks of can be gone by now, so it is a help to read and no reason to
    write.
    - *When the main region cannot be used*, `mount()` fails with `reads_copy`, if the
      up-case table that the backup speaks of has its checksum and the bitmap marks the
      volume's own clusters. A read that failed is not tried again: the next could be of
      another card.
    - *`mount_from_copies()`* mounts it from the backup, to be read only. That one does
      not know whether the volume was dirty ("implementations shall treat the contents of
      the VolumeFlags and PercentInUse fields as stale", 3.1), so it counts as dirty. No
      option makes such a volume write. It also passes over a sector of a directory, the
      root's among them, that cannot be read: the other files are listed and read,
      `next()` counts what it passed over in `damaged`, and a name that is not found fails
      with `io`. `mount()` fails with `io` when a sector of the root is lost.
    - *No repair writes the main region from the backup*: nothing on a disk without it
      proves whose the disk is by now. `repair_from_copies()`, which mounts and repairs in
      one call, refuses with `reads_copy` too. Copy the files off, then format. The backup
      is never written either (3).
    - *Any repair* reads sector 0 again before its first write, and fails with `io` when
      the disk is not the one that was mounted.
    - A sector of the allocation bitmap that cannot be read is made anew from the entry
      sets. Is it still bad after it was written, `repair()` fails with `io`: everything
      can be read, and nothing else is written.

A torn set cannot be made rarer at no cost: the checksum, the modify time and the lengths
lie in 62 bytes of one sector and must change together. Writing a new copy of the set and
then deleting the old one, as a growing directory does, would avoid it for two more writes
and two more flushes at each `sync()` of a file that grew.

### Ownership and frames

The volume owns its sector cache and up-case room (the caller's spans, which must outlive
the volume) and lends one sector at a time to the device, awaiting each request. File data
moves through the cache, except for two or more whole neighbouring sectors, which go
between the device and the caller's lease in one request (Limits and frames). Operations
are not cancellable, must not run concurrently on one volume (there is no lock), and each
must finish before the volume is destroyed. An `exfat::file` is a plain value (first
cluster, cluster count, lengths, the positions of its entry set): two handles writing one
file, a handle kept across `remove` or `rename` of its file, or a directory handle kept
while that directory grows, are not supported (the volume cannot see them). A handle or
cursor of an earlier mount is refused (`invalid_argument`; after 32,768 mounts of one
volume object it fits again), and so is every call on a volume that is not mounted. `open`
with `write = false`, or of a file marked read-only, gives a handle whose writes and
truncates fail with `read_only`. Nothing else is allocated, but coroutine frames come from
the default pool (the deepest chain is a create in a growing directory: `open`,
`create_entry`, `free_run`, `grow_dir`, `grow`, `extend`, `to_chain`, `fat_put`, `load`,
`sector`, `victim`, `sync`, `write_back`, the device's awaiter; `search`, `put_set` and
`grow_dir` hold a 608-byte set each).

## Limits and frames

- An operation takes up to 6 KB of coroutine frames at once, with GCC 14 in a debug build
  and with an optimizing Clang 20 alike: `mkdir`, `rename` and `open`. A repair takes 8
  and 10 KB (`examples/exfat_cost.cpp`). `stat` and `next(cursor)` return a name, 1.1 KB
  twice, and `next(cursor, entry)` does not. Clang would make one frame of a call and what
  it calls, so the coroutines that ask the device or run once are kept apart (`noinline`;
  `tests/frames.json` holds the budgets).
- `free_bytes()` reads the bitmap at each call: 128 KB for 128 GB in clusters of 128 KiB.
  With 64 KB of memory for it that is 2 requests, without memory 256 of a sector.
- Sector size: the device's block size, 512 to 4096 bytes; clusters up to 32 MiB.
- One FAT is used (with two, the active one; TexFAT is not supported); files up to 2^62
  bytes; names up to 255 UTF-16 units; paths of any length (no `.` or `..` components:
  `invalid_name`); directories up to 256 MiB (6.2.1).
- One request moves whole sectors in neighbouring clusters, up to the device's transfer
  limit, when the lease's memory there meets the device's alignment; in a file with a FAT
  chain, also to the end of what the cached FAT sectors show. So give `read` and `write`
  aligned leases and offsets at whole sectors: other data moves one sector a request. A
  read also stops before a sector that only the cache has, and at the valid data length.
  Sectors read this way are not cached: reading them again asks the device again.
- A write past the valid data length writes the zeros of the gap one sector a request.
- After a `write` that fails with `io`, both lengths and the entry set are as before, the
  bytes in its range may have changed (those past the valid data length still read as
  zeros), and clusters it took stay with the handle (written again through it, or lost
  until a repair).
- The cache holds at least 4 sectors (`static_assert`), more than a step needs at the same
  time (`detail::sectors_a_step`): an entry set spans up to three; the mount's look at a
  system cluster's bit takes three too (its chain's FAT sector, the bitmap's and the
  bitmap's own); a cluster's bit or the next directory entry two; every other step one.
  `block::slot_to_reuse` keeps those a step has while it loads the next.
- The up-case table needs room for its mappings (`unsupported` when it does not fit).
- The checker needs a bitmap of `check_bitmap_words(layout)` words (a bit a cluster:
  reached), a repair `repair_bitmap_words(layout)` (a second bit: claimed twice); both
  walk directories to depth `max_check_depth` (32). A repair walks the tree four times,
  six with a torn file, and six more for each level of torn directories in one another.
- Allocation scans the bitmap from a hint, 64 clusters at a time and a bitmap sector after
  another: with a nearly full large volume, most of its time is reading those sectors.
- A lookup reads the whole directory up to the name. It leaves a set at the first entry
  that shows another name (its length, then 15 characters an entry); only a set with the
  name is summed, so another file's bad checksum costs nothing there. The stored NameHash
  is not used to reject: a file whose hash alone is wrong (`check()` counts it) is found.

## Known hazards

- **A dirty volume is read-only until repaired** (point 7): a composition that mounts
  for writing checks `needs_repair()` and runs `exfat::repair()`. After a cut mid-rename
  the file keeps one of its names, either one.
- **A failed operation can leave the volume read-only until a repair.** A device error, or
  a refused coroutine frame (`out_of_space`), can break a `rename`, or a `create` or
  `mkdir` that makes its directory grow, between its two entry sets (point 3). After an
  operation that failed, look at `needs_repair()`, and run `exfat::repair()`: no remount
  is needed, and the file has one name after it, either one. A pool that has nothing left
  refuses the operation's first frame, and that leaves nothing to repair.
- **After a failed flush, anything read may be gone**, file contents included, until the
  device is reopened or loses its power: it may go on showing writes that it lost, as
  Linux does for a file. So after `io` call `sync()` again a few times; `abandon()` before
  that gives up what the volume could still write, and the repair of the next mount
  believes the directories that the device shows. Who has to give up asks `take_unsafe()`,
  and after the next mount of the same medium calls `write_again()` with each of those
  places and then `sync()`, before the repair, as `drive` does. After `writes_lost` write
  again from memory all that came after the last good `sync()`, and do not read to find
  out what is missing (decision 0241). When another volume on the same device had the
  failure, only `other_flush_failed()` tells this one.
- **A disk that says yes to a flush and does nothing.** None of the points above holds
  there after a power cut: a file that `sync()` made safe can be gone, old, or have bytes
  that nobody wrote to it. `mount()` or `repair()` can fail with `corrupt`, and then all
  files are lost to this library.
- **A failed operation can leave clusters that no file has**: a `write`, `truncate` or
  `remove` that a device error or a refused frame broke off, or a chain longer than its
  file. They cost room and no data; `exfat::repair()` gives them back, also on a volume
  that does not ask for one.
- **A device whose sector 0 is not exFAT's does not mount from its backup boot region**
  (`not_exfat`). What formats a card with another file system, or writes a partition table
  or zeros to its start, can leave the old exFAT backup in sector 12, and a mount from it
  would write into the new contents. So a sector 0 that can be read has to have
  exFAT's name (bytes 3 to 10) before the backup counts. A volume whose sector 0 was
  erased needs that sector restored by a tool that a person starts. Linux's driver never
  uses the backup; `fsck.exfat` asks for the same name first. Of a sector 0 that cannot be
  read nobody can say whose it is.
- **An old backup boot region can speak for a disk that is no longer exFAT's** (point 14),
  when sector 0 cannot be read. A FAT32 that is there now has its own copy in sector 6,
  and the mount fails (`io`), as it does when the bitmap that the backup speaks of does
  not mark the volume's own clusters. What another system left alone passes:
  `mount_from_copies()` lists the old files, and those that it has written over give its
  bytes, since exFAT has no checksum of a file's data. Nothing is written, and no repair
  takes such a disk.
- **A name behind a lost sector of a directory may be a deleted file's.** After
  `mount_from_copies()` the sector that is gone may have held the directory's end, and
  what stands behind an end is what was there before. `entry_info::may_be_deleted` says
  so; the bytes of such a file can be another one's.
- **A sector that cannot be read and has no copy is gone** (point 14), with what stood in
  it: a directory's, with the sets of every file there; a file's own data; the FAT's, of
  which exFAT has one, with the chains in it. The root directory's chain is in the first
  sector of the FAT: without that one the volume does not mount (`io`), and
  `mount_from_copies()` gives the files of the root's first cluster. It is written
  when a file whose clusters do not follow each other grows, or the root does. On a drive
  whose sectors have 4096 bytes, and which reports blocks of 512, a cut write takes its
  seven neighbours too. The boot region has its copy there also: VolumeDirty is in sector
  0, and the backup of it in sector 12, which is another sector of the disk wherever the
  volume begins.
- **A torn directory sector hides the file being changed in it until a repair** (points 6
  and 9): exFAT's set checksum makes any partial set invalid. Of cuts that tear the sector
  while a synced log grows, 4 to 11% do this, by how the device tears. Until
  `exfat::repair()` runs the file is not listed (`dir_cursor::damaged` counts it), and
  opening it fails with `corrupt`. A directory whose set is updated in place (point 3)
  hides with everything below it, and comes back with it.
- **A file that a repair brought back can hold another file's bytes at its end, a deleted
  one's too** (point 9): its length can be longer than what was written to it, and the
  rest of its clusters is what they held before. Do not hand such a file on, or trust its
  end, before it was truncated to what the application knows to be its own; the
  `repair_note` names it. The same can follow a damaged length that is not a power cut's.
- **A contiguous file with both lengths past the volume stops a repair** (`corrupt`): it
  has no chain, so nothing says where it ends, and a guess could take the next file's
  clusters. The volume stays readable and refuses writes.
- **Two files that claim one cluster alike stop a repair** (`corrupt`, point 8), as when a
  wrong length and valid data length end among allocated clusters: the volume stays
  readable and refuses writes until one of the files is removed by other means (this
  library offers none: copy the files off and format). One of the files that collide holds
  another's bytes, and the report gives the number of clusters only, not the files' names,
  so compare the copies with what they should hold.
- **A wrong length that runs only into free or lost clusters is not cut back**: nothing
  else claims them, so the file keeps them, with whatever they hold.
- **Two handles to one file** (or a handle to a removed or renamed file) can corrupt the
  volume; the API does not track open files.
- **A caller's loop of awaits that complete at once grows the stack** in a debug build:
  `next()` on a cached directory completes without suspending, so code listing thousands
  of entries in one coroutine, built with GCC at `-O0`, can overflow it.

## Not supported

TexFAT (the second FAT and bitmap are not kept), the volume GUID and other benign entries
(kept as found with their SecondaryCount secondaries, skipped), critical primary entries
this library does not know (8.2: one in the root fails the mount with `unsupported`, and
neither check nor repair runs; one in another directory, like any critical primary but a
file there, is reported by the checker as an invalid directory and deleted by repair,
while listing skips it), vendor extension and allocation entries (a set holding them is
read, and its clusters are not counted by the checker), timestamps from a clock (the
composition sets one with `set_time()`, which holds over a mount; access times are not
updated; 10 ms and UTC offset fields are written as zero), PercentInUse (0xFF, "not
available", from the first mount for writing), the volume label after formatting, rename
replacing an existing name, TRIM.

## Verification

- `exfat_test`: every operation, the boot regions, interop with `mkfs.exfat` and
  `fsck.exfat -n` (a skip without them), and a power cut at every write of a workload.
  `exfat_cache_test`: a cache full of dirty sectors. `exfat_run_test`: data in runs of
  sectors. `exfat_lookup_test`: lookups in damaged directories, names in other spellings
  and in two sectors, and free clusters found.
- `exfat_space_test` (4 cases): `free_bytes()` against the checker's count, over bitmaps
  that end at each bit of a byte, its requests, and after one that failed.
- `exfat_check_test`: each kind of damage found and repaired, and whose a cluster is.
  `exfat_mend_test`: sets whose checksum alone is wrong; the read-only mark and the times.
- `exfat_torn_test`: every byte of a torn sector old or new, 2,000 draws a case.
  `fat_exfat_format_test`: a device that `fat` or `exfat` formats over the other's volume.
- `exfat_step_test` (4 cases): each operation broken off at each step, by a refused frame
  and by a failed request.
- `exfat_flush_test` (13 cases): points 12 and 13. Each write and flush of nine changes,
  a mount and an unmount fails in turn; what is then called saved survives a power cut,
  and a cut in the next try costs no other file.
- `exfat_unreadable_test` (5 cases): point 14. Cuts on a drive that cannot read what they
  tore, found by `sim::search`, and boot regions and bitmaps that stay bad.
- `exfat_copies_test` (6 cases): point 14, what the backup must not do, and what is read
  beside each lost sector of the root directory. `exfat_lost_test` (7 cases): the same for
  the FAT, and with sector 0 lost too.
- `exfat_unmounted_test` (3 cases): each call on a volume that is not mounted.
  `exfat_stack_test` (1 case): a file ten times as long takes no more stack.
- `exfat_fuzz`: random volumes; every call ends, none reaches past the last sector.
  `exfat_repair_fuzz`: damaged ones, whose untouched files a repair leaves as they were
  (which those are is tested by `exfat_repair_check_test`).
- Images on USB storage format, write and check a volume.
- [USAGE.md](USAGE.md)'s examples print what is expected; power cuts on its recorder
  (`exfat_records_test`, 3 cases) and its camera (`exfat_clips_test`, 2 cases).
- Per-test evidence: `tests/README.md`; mutations: `tests/mutations.json`; the frames'
  budgets, which `exfat_frames` checks: `tests/frames.json`.

## Benchmarks

`exfat_bench`: `stat` of the 64th long name in a directory, a 64 KiB overwrite and read
through a 16-sector cache, create and remove, `stat` in a directory of 1000 files, and one
free cluster found in a volume of 40,000. 2026-12-23, AMD Ryzen 9 5950X (32 hardware
threads, WSL2, not pinned), linux-clang (clang 20, optimized), under the measurement lock
(1-minute load 0.78 to 0.97), `tools/bench/collect.py --runs 5 --ab`, fastest median of
five, beside the version that decoded every entry set it passed and tested the bitmap a
bit at a time:

| Benchmark | µs/op | before |
|---|---|---|
| `stat` of the 64th long name in a directory | 6.76 | 24.4 |
| `stat` of the last of 1000 names of one length | 122 | 444 |
| `stat` of a missing name among 1000 of its length | 123 | 438 |
| `stat` of the last of 1000 names of mixed length | 88.9 | 338 |
| `stat` of a missing name among 1000 of mixed length | 89.4 | 335 |
| take and give back the one free cluster of 40,000 | 1.17 | 348 |
| create and remove a file (a sync each) | 1.07 | 1.49 |
| 64 KiB overwrite of a file (16-sector cache) | 1.23 | 1.23 |
| 64 KiB read of a file (16-sector cache) | 1.01 | 1.01 |

Rejecting by the stored NameHash too would make the names of one length 21 to 23% faster
(95 µs) and those of mixed length no faster; it would lose a file whose stored hash alone
is wrong, which is found today. One sector a request, the overwrite and the read took 20.8
and 16.3 µs (same machine and day, load 0.95 to 1.11).
