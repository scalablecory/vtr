# fat tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/storage/fat/tests/mutations.json`),
each killed by the test it names. The sync group order and the two syncs before freeing
(in `remove` and a shrinking `truncate`) survived the crash sweep, whose fresh volume's
free clusters are zero, until the write-order tests were added.

`tests/harness.hpp` holds what the test binaries share: the disk, the volume helpers
that run each operation to completion, format, and the disk sizes.

## fat_test

`tests/fat_test.cpp`:

- Names: UTF-8 and UTF-16 both ways, malformed input, valid names, exact 8.3 names,
  basis names, numeric tails, the checksum.
- Boot sectors with each field out of range refused; format by size for FAT12, FAT16 and
  FAT32, mounted clean; mount refusals and I/O errors; the dirty flag set while mounted
  and cleared by unmount.
- Files (long and short names, case-insensitive lookup, reads at offsets, overwrite,
  append, a zero-filled gap, truncate down, to a cluster boundary, up and to zero, open
  modes, remove giving the clusters back) on each FAT type, again with a four-sector
  cache (every eviction path); FAT12 entries across a sector boundary.
- Directories (nesting, growth past a cluster, listing, `not_empty`, `not_dir`,
  `is_dir`); unique short names and a full fixed root; no space leaving the volume
  unchanged; a failing device and a read-only mount.
- The checker finding a lost cluster, differing FAT copies, a cross-link, a chain into a
  free cluster, a size mismatch, orphan and mis-summed long names, a wrong `..` and a
  directory loop; reads of a corrupt volume ending with `corrupt`; the flushes
  of a sync.

### Interop

A skip without the tools: images made by `mkfs.fat` (FAT12, FAT16, FAT32) with a
directory and a long-named file written by mtools, read and checked by this library;
files and a directory written by it, then `fsck.fat -n` clean and `mtype` reading them;
this library's format checked by `fsck.fat -n`.

### Repair

Each kind of damage the checker finds, repaired and clean from a new mount; a chain into
a free cluster cut before a new file takes every free cluster and the file grows; writes
refused until then; a FAT32 root chain into a free cluster; truncate of a looping chain
refused; a looping chain under a size past the volume ending in `corrupt` for reads and
writes; 200 appends at 3200 clusters costing 4 sector reads, as at the start (1).

### Write order

On a write-through device cut at every write (a write is durable when issued, so the
cut shows the issue order), on a volume whose only free clusters hold old nonzero bytes:
a directory grown into such a cluster never lists them, and a file removed or truncated
to 0 never names the bytes of the new file that reuses its clusters in the same sync.

### The volume's bounds

"a handle naming a sector past the volume is refused" (a `file` whose entry names the
sector after the volume: the write is `corrupt`, the disk after it untouched) and
"chains and entries out of range never reach past the volume" (three damages on a disk
with a fenced tail). Every LBA the volume computes comes from a layout
`parse_boot_sector` bounds, so the second holds without `sector()`'s check too; the
first fails without it.

"a directory entry's cluster past the volume is a bad chain, not a bitmap read" (check
given a bitmap of exactly `check_bitmap_words()` words, repair one of
`repair_bitmap_words()`, with all-ones words after it): the checker counts a bad chain and
no cross-link, and writes nothing past the bitmap. It fails without ASan when the range
check before `marked()` is removed.

## fat_cache_test

`tests/fat_cache_test.cpp`: the cache holds only dirty file data, then a file grows by a
cluster whose FAT entry is in another sector than that of its last one: two sectors on
FAT16, four on FAT12 (clusters 341 and 1365, each entry across two), with 16 slots and
with 4. It ends within the reads of one scan of the FAT, and the volume checks clean.

And a miss with 4 slots that all hold dirty FAT sectors of a file just removed (FAT32): the
sync it needs loads FSInfo into the slot already chosen. FSInfo's new free count is on the
disk before the slot is taken, and after a remount it agrees with the FAT.

## fat_run_test

`tests/fat_run_test.cpp`: file data that goes between the device and the caller's buffer
in runs of sectors (the rules themselves are `block_run_test`'s,
`libraries/storage/block`).

- Requests: a contiguous 1 MiB file on FAT12, FAT16, FAT32 and with 4 KiB blocks, written,
  then read by a new mount with a cold cache: at most one for each device limit, plus a
  few for each FAT sector.
- A cached sector inside a run: a dirty one at the first, a middle and the last sector of
  a read, and two of them, with 512-byte and 4 KiB sectors, is taken from the cache and
  still reaches the disk at `sync()`; a write replaces clean and dirty copies; a write
  that fails drops the clean ones, as the device may hold other bytes there, and keeps the
  dirty.
- Failures in a later run: a read returns the bytes before it in the lease; a write leaves
  the size, and made again through the same handle gives the file.
- What a run does not fit: transfer limits of 1, 3, 8 and 32 blocks; a buffer off the
  device's alignment; a chain that enters a free cluster, a cluster past the volume or an
  early end (the good part, then `corrupt`), or turns back (its own bytes, up to the
  size).
- Order: a growing write cut at every one of its writes, on a volume whose free sectors
  hold `0xEE`, write-through and with a volatile cache (8 seeds of lost, torn and
  reordered writes): the entry never has the new size without the new bytes. Three writes:
  one that starts inside a sector, one of whole sectors, and one inside the file's last
  cluster, after which the run alone asks for the flush.

## fat_crash_test

`tests/fat_crash_test.cpp`, a test of its own because its sweeps are most of the
component's test time. The guarantees in the README's "Crash consistency": a workload of
creates, appends, a new directory with twelve entries, a truncate, a remove and an
overwrite, from a volume whose FAT copies already differ, with a power cut at every one
of its writes on FAT12 (a four-sector cache, which syncs in the middle of operations) and
FAT16 (a sixteen-sector one), three fault draws each, and at every second on FAT32 with
FSInfo (lost, torn and reordered unflushed writes). After each: the volume mounts, found
dirty and refusing writes; no cross-link, no bad `.`/`..`; the three untouched files read
back exactly; a file synced before the cut reads back exactly. Then `repair()`: the
checker finds the volume clean, every file the workload touched holds bytes of one of
its versions, and writes after it (two removes, a file reusing what they freed, a new
entry) leave it clean with every file intact. `VTR_CRASH_DRAWS=16` multiplies the draws
for a soak.

One recorded sweep: 309 cuts on FAT12 and FAT16, all mounted, 143 clean, 131 with lost
clusters, 50 with FAT copies differing, 28 with a size mismatch, 7 with orphan long
names, 166 changed by repair; 27 cuts on FAT32, 16 clean, 2 with FSInfo stale.

No cut in the sweep leaves a volume whose repair is refused: the test requires each to
succeed, with no undecided cluster. The checker finds no cross-link before the repair in
any of them, and without one there is nothing to decide.

## fat_unreadable_test

`tests/fat_unreadable_test.cpp`: what a cut tore cannot be read until it is written again
(`memory_device::torn_blocks_fail`). `sim::search` looks for an evening after which a
camera's card does not open, has lost a photo whose `sync()` had returned, or cannot take
the next one: 1,000 seeds with FAT16, 60 with FAT32, and 300 and 40 in which the camera is
switched off four nights in a row while it repairs. In the end both FATs say the same,
every sector before the files can be read, and `fsck.fat -n` finds nothing where it is
installed. A photo that only the second FAT knows is given after a check, and each check
in the search finds it right. Single cases put the bad sector where they want it: FAT32's
sector 0 (read from the backup, and written again, byte for byte, only when asked for by
name), one that stays bad (read only, with `io`), another system's (`not_fat`), no backup
(`io`), FSInfo, and a sector of the FAT that goes bad after the mount.

Not covered, and why: a torn directory or data sector (it has no copy: "Known hazards");
FAT12's sector 0, and 4096-byte sectors under blocks of 512 (the same).

## fat_copies_test

`tests/fat_copies_test.cpp`: a card with FAT32 and two files, of which one copy is old or
wrong. After whatever a program does with it (mount, repair, a new file, unmount) both
files must be there: with a second FAT as the format left it, the first one's sector lost
for a while and for good; with a card that a PC was writing; and with `ExtFlags` that name
the second FAT, sector 0 lost. One case has a table of eleven cards, each with the first
FAT's first sector lost: two are as a cut leaves them and are repaired, nine have one sign
that no cut leaves, and not a byte of them changes. In one the lost sector takes no write
either, and the repair does nothing else. The last one exchanges the card under a mounted
volume, with one read that fails.

## fat_torn_test

`tests/fat_torn_test.cpp`: a card that leaves the sector being written part old, part new,
in two shapes: `any` (a torn range anywhere in it) and `new_prefix` (new bytes, then old
ones). A sweep cuts at every write of its workload, or only at the directory sector's when
the case is about the entry. A sanitizer's build and one without optimization take a fifth
of the draws.

| Case | draws | `any` | `new_prefix` |
|---|---|---|---|
| 14 new files in deleted slots, 14 victims (1000 and 100 a write) | 14,000 and 1400 cuts | 0 cross-linked | 0 |
| new files whose clusters pass 256, 40 older ones on the clusters that a torn number names | 5000 each | 0 cross-linked, 0 refused by the plain repair | 0, 0 |
| the same: the first bytes of empty files; new directories; files made empty; rewritten | 5000 each | 0, 0 | 0, 0 |
| new files up to a second directory sector full of stale entries (200 a write) | all | none comes back | none |
| appends that take a size from 240 to 256 | 5000 each | 30 with a file cut short | 153 |
| a copying repair cut short (100 a write) | over 500 cuts each | all finished by the next | all |
| a format over zeros, `0x55` and an old volume (300 a write) | 1500 to 1800 cuts each | 0 mount unclean | 0 |

Before the fixes the first gave 9 of 800 cuts and 22 of 200, and the last 33 to 446 of
1200. Cross-linked before the fix, of 5000 in the two shapes: new files 7 and 46, first
bytes 33 and 68, directories 1 and 6, made empty 0 and 3, rewritten 1 and 6; the plain
repair may refuse such a volume. In each volume with a file cut short `keep_tails` keeps
every synced byte. The rest of the cases count the writes and flushes of each operation,
and fail the write that clears a slot.

## fat_claims_test

`tests/fat_claims_test.cpp`: two entries on one cluster (README, "Crash consistency" point
8), on FAT16. The damaged file is the root's first entry or its last, so that its victim
is found after it and before it: a first cluster inside another file, or a link into one,
costs the damaged file only; one claim under two names leaves the first; a sound claim to
part of a file, to a whole one with another size, or to a directory's cluster changes no
byte of the disk, refuses writes and leaves the volume dirty. A directory without its own
`.` and `..` proves nothing (a file's data in its place, one that looks right but for the
two names; an entry naming the directory it is in), nor does a file in one. The FAT32 root
keeps its cluster. Eight shared first clusters are repaired, nine refused. A bitmap one
word short is refused.

A file of size 0 that names a cluster takes none of another file's, also with tails kept
and also when there are more such files than a repair notes at once.

With options: six ways of sharing clusters, with a file and with a directory, each from
before and from after its victim, copied and emptied; a directory whose chain runs into a
file, which is copied before the directory's repair writes into it; twenty pairs; a copy
without room, tried twice, which gives back what it took; and what the notes and counts
say, with tails kept and cut.

## fat_step_test

`tests/fat_step_test.cpp`, with `vtr/allocators/testing/refuse_nth.hpp`: an operation is
run again and again, broken off at its first step, its second and so on: the n-th
coroutine frame refused, the n-th request failed, alone or with all later ones. After it
the volume takes a new file, no file has another's bytes, and `repair()` without a remount
leaves nothing. A mount, on FAT16 and FAT32, works when it is called again. What stays, in
steps of one fault alone (GCC takes a frame for every inner call, Clang for few):

| Operation | GCC frames: steps, lost, long | Clang frames | Requests |
|---|---|---|---|
| create | 23, 0, 0 | 17, 0, 0 | 3, 0, 0 |
| mkdir | 33, 12, 0 | 19, 3, 0 | 10, 0, 0 |
| append 2000 bytes | 27, 0, 5 | 18, 0, 2 | 5, 0, 2 |
| truncate to 700 of 3000 | 28, 1, 4 | 17, 0, 1 | 5, 0, 2 |
| extend to 9000 | 71, 0, 49 | 51, 0, 35 | 16, 0, 13 |
| open that empties | 23, 5, 4 | 15, 1, 1 | 4, 2, 2 |
| remove | 20, 4, 0 | 14, 1, 0 | 4, 2, 0 |
| rename, to a longer name | 44, 0, 0 | 29, 0, 0 | 9, 0, 0 |
| rename, into another directory | 38, 0, 0 | 24, 0, 0 | 8, 0, 0 |

`lost`: a cluster that no file has; `long`: a chain longer than its file. A rename asks for
a repair after 5 of GCC's frames, 2 of Clang's and 4 of the requests, all from the sync that
makes the new name count on; before that the new entry is taken back, and nothing is left.

## fat_rename_test

`tests/fat_rename_test.cpp`. The sweep cuts the power at each write of six renames, 300
times each (12 on FAT32, whose disk is large), and leaves the sector torn in the two shapes
of `fat_torn_test`. Of 18,120 cuts, 6 times two in the table, none left the file without a
name or with other bytes, or a part of a name as a file, and after each repair one name had
them all:

| From | To | Cuts | Both names, `any` | `new_prefix` |
|---|---|---|---|---|
| long | short | 1200 | 291 | 350 |
| short | long | 1500 | 310 | 341 |
| short | 255 characters | 2100 | 301 | 269 |
| long | long, in a directory that has to grow | 2700 | 298 | 353 |
| long | the same in capitals (a lookup finds one of the two) | 1500 | | |
| long | short, in another directory, FAT32 | 60 | 14 | 15 |

With both, the repair emptied one of them every time.

## fat_flush_test

`tests/fat_flush_test.cpp`, on `vtr/block/testing/failed_flush.hpp` (decision 0241), with
the smallest cache and on a disk that loses writes in a failed flush and goes on showing
them until the power goes. The sweeps, on FAT12, FAT16 and FAT32:

| What fails in turn | Runs | Then |
|---|---|---|
| each write and flush of nine changes and their `sync()` | 1048, 1048, 149 | the change is made again and saved (`writes_lost`: by a new mount), the power goes, and every file is as it was called saved |
| the same, and the power at each write of the next try | 1758, 1767 (FAT12, FAT16) | the volume mounts, a repair finds no more to do, and no other file has changed |
| each write and flush of `unmount()` | 96, 104, 14 | a volume that took another write asks for a repair, one that did not is unmounted again |
| each write and flush of `mount()` | 32, 48, 6 | the second mount takes a file, and the volume asks for a repair after a cut |

For the second, every free cluster held a directory once: a new one that is named before
it is emptied would show old files. Single cases: twenty failed flushes and a good one;
the smallest cache full of sectors that wait; `writes_lost` until another mount; a device
without a cache, which loses nothing; a flush whose answer never came; handles and cursors
of an earlier mount; the free count in FSInfo.

## fat_fuzz

Random volumes on disks sized for FAT12, FAT16 and FAT32 (the first input byte picks),
mounted, checked, walked, every file read, then a file created, written, read, truncated
and removed and a directory made; every call must end, and no request may reach past the
volume's last sector (`vtr/block/testing/fenced_device.hpp`). The checker's bitmap is a
heap vector of exactly the words the volume needs, so ASan reports an index past it.
Seeds: `mkfs.fat` images of each type with a directory and long names,
`fuzz/corpus/fat12_short_volume` (a volume 200 sectors long on the 256-block disk, the
first file's chain one cluster past the end), and `fat16_dir_cluster_past_volume` and
`fat32_dir_cluster_past_volume` (the root's subdirectory entry naming cluster `0xfff5` and
`0x0fff0003`, which the checker must range-check before its bitmap), and
`fat12_full_cache_append` (a FAT12 volume on which the write filled the cache and then
needed a FAT entry across two sectors, which never came together).

## fat_repair_fuzz

`fuzz/repair_damage.hpp`: a volume of the type the first input byte picks, with 19 files
whose bytes are known (long names, two chains each through the other, directories in
directories, a file that holds a copy of a directory), up to 16 damages of five bytes each
(a field of an entry, one entry's claim written into another, a link in either FAT, a byte
of a directory), then `repair()`. Each file has the list of bytes it rests on: its slots,
its links in the active FAT, and the same of the directories above it. A file none of
whose bytes differs from the sound image's has to be there byte for byte, under its own
entry or one that made the same claim, whether the repair succeeded or gave up. The same
damage is then repaired with options, by the first byte: copies, copies and kept tails, or
kept tails alone. After a repair that succeeded the checker finds nothing but a wrong `.`
or `..`. Seeds: `first_cluster_moved`, `first_cluster_moved_5` and `first_cluster_moved_7`
(FAT12, FAT16 and FAT32: `/FIRST`'s first cluster inside another file), and the first
campaign's corpus. On the repair that let the first entry found keep a cluster, 29 of
those 443 inputs lose a file. `fat_repair_check_test` checks the harness itself on each
type: which files a damage touches, and that a file gone, cut or changed counts as lost.
