# fat

Status: experimental (0.1.0). Decision 0051.

Names: target `vtr::fat`, include `<vtr/fat/...>`, namespace `vtr::fat`.

FAT12, FAT16 and FAT32 with long file names (Microsoft FAT specification, 2005-08-30),
read and write, over any `io::block_device`: a whole disk, or a partition through
`block::slice`. Portable and freestanding; it allocates only its coroutine frames. It is
not exFAT, which cards over 32 GB usually have (`exfat`). [USAGE.md](USAGE.md) shows it in
use.

- Files and directories by UTF-8 path: open (create, exclusive, truncate), create, read,
  write (extending, zero-filling a gap), truncate, mkdir, remove, rename, stat, list.
- mkfs: the type by size or as asked, two FATs, an optional label; FAT32 with FSInfo and
  a backup boot sector.
- A read-only consistency check as `fsck.fat -n` makes it, and a repair (below).
- `fat::drive`, which finds, mounts and repairs the volume of a card by itself, for a
  program that keeps a few files there. The library [`drive`](../drive/README.md) has its
  contract.

API: `vtr/fat/drive.hpp` (`fat::drive`), `vtr/fat/fat.hpp` (`fat::volume`, `parse_boot_sector`), `vtr/fat/format.hpp`
(`fat::format`), `vtr/fat/check.hpp` (`fat::check`, `fat::repair`), `vtr/fat/name.hpp`
(UTF-8 and UTF-16, 8.3 and numeric-tail short names, the long-name checksum); each
header's comments give the contracts.

Untrusted input: the volume's contents (boot sector, FATs, directories, long-name entries), fuzzed by `fat_fuzz` and `fat_repair_fuzz`.
Footprint gate: `fat_footprint`, `m1_footprint_uefi`.

## Files

Header-only.

- `include/vtr/fat/fat.hpp`: `volume<D, CacheSectors, Letters>` with its sector cache,
  path operations, `file` and `dir_cursor`; `parse_boot_sector` and `layout`;
  `mount_options` and `volume_stats`.
- `include/vtr/fat/error.hpp`: `error`, a text for each (`describe`), and `result`.
- `include/vtr/fat/detail/fat_impl.hpp`: the bodies of `parse_boot_sector`, mount,
  sync, the path and the file operations.
- `include/vtr/fat/detail/fat_table_impl.hpp`: the bodies of the sector cache, the dirty
  flag, the FAT and the chain walks.
- `include/vtr/fat/detail/fat_dir_impl.hpp`: the bodies of the writes, directory
  entries and FSInfo.
- `include/vtr/fat/detail/fat_rename_impl.hpp`: the bodies of `create`, `rename`, and of
  `delete_entry`, which `remove` uses too.
- `include/vtr/fat/drive.hpp`: `drive`, and `drive_system`, FAT as the library `drive`
  wants a file system to be.
- `include/vtr/fat/name.hpp`: 8.3 and long names: UTF-8 and UTF-16 conversion, case
  rules (`all_letters`, `ascii_letters`), validity, numeric-tail short names and the
  short-name checksum.
- `include/vtr/fat/format.hpp`: `format`: boot sector, FSInfo and backup for FAT32,
  zeroed FATs and an empty root.
- `include/vtr/fat/check.hpp`: `check` and `repair`, the read-only consistency check
  and the repair of a mounted volume, over a caller-supplied cluster bitmap; the bodies
  of the checker's walk are in `detail/check_impl.hpp`.
- `include/vtr/fat/detail/check_claims.hpp`: which of two entries keeps a cluster both
  claim.
- `include/vtr/fat/detail/check_copies.hpp`: the sectors that cannot be read, the proof
  that the second FAT may stand for the first, and what is written from it.
- `include/vtr/fat/detail/check_settle.hpp`: one file's size and chain made to agree, the
  copy or emptying of a file that shares clusters, and the notes.

## Ownership, cancellation, allocation

The volume keeps its sectors in the caller's memory and suspends only on the device; what
it allocates are its coroutine frames, from the default pool ("Ownership and frames"
below).

### Errors

Every operation gives a `fat::result`: its value or a `fat::error` (`error.hpp` has them,
and `describe()` a text for each). `writes_lost` means that a failed flush may have lost
file data ("Crash consistency", point 9). `io` is the device's failure, `corrupt` and
`not_fat` are about what stands on it; `needs_repair` and `read_only` refuse a write
before it changes anything. `reads_copy` is a file or a write that only an unproven second
copy would allow (point 13). `no_space` leaves a `write` or `truncate` as if it had not
been called; it means no free cluster, or no free slot in the root directory of a FAT12 or
FAT16 volume. After `io` see "Limits and frames". The lease of a `read` or `write` always
comes back, a `read`'s with the bytes before the error. `next` ends a directory with
`not_found`. A call throws only `out_of_space`, when the pool has no memory for its frame.

### Crash consistency

FAT has no journal; what this library guarantees after a power loss, with a device that
keeps the decision 0051 contract (flushed and FUA writes survive; unflushed ones may be
lost, torn or reordered):

1. **Order.** Dirty sectors are written by `sync()` in four groups, each followed by a
   device flush: file data and the sectors of clusters allocated since the last sync (a
   new directory's first cluster included), then the first FAT and FSInfo, then the FAT's
   other copies, then directory sectors. So no cut takes a sector of both FATs, nor do two
   in a row that hit the sector with the mark (point 13). When a
   file got its first cluster since the last sync, the directory sectors go out twice, the
   first time with a size of 0 in that file's entry (point 5), and a flush follows each. A
   dirty FAT or directory sector the cache must evict makes a full `sync()` first. Data
   that reached the device between syncs (evicted from the cache, or written there
   directly by `write`) is flushed before the next FAT write.
2. **remove and shrinking truncate** make the directory change durable (a `sync()`)
   before any cluster is freed, so a cluster is never named by a durable entry and
   reused at once. `remove` deletes the entry in that sync, and the parts of its long name
   after it: a cut leaves the file under its whole name or not at all.
3. **What a completed `sync()` or `unmount()` wrote stays on the volume.** When the file
   is changed again and power fails during that change, a device that tears a sector can
   mix the bytes of its size. A size that comes out too small hides synced bytes:
   `repair_report::tails` counts such files, `repair_options` names them and keeps the
   bytes when asked ("A torn directory sector" under "Known hazards").
4. **Files and directories not changed since the last completed sync are never
   damaged**: a torn sector holds bytes of its old or new contents, and the entries of
   other files are the same in both.
5. After a power loss the volume mounts, and the checker (and `fsck.fat`) may find only:
   lost clusters (allocated in the FAT, named by no entry), FAT copies that differ, orphan
   long-name entries, and, for a file being written, truncated, created or removed when
   power failed, a size that disagrees with its chain or a chain that ends in a free
   cluster; and on FAT32 a FSInfo free count that disagrees with the FAT (`fsinfo_stale`).
   Never a broken `.` or `..`, and never two entries that claim one cluster but the two
   names of a file that was being renamed (point 11), also when a sector was torn between
   the bytes of a cluster's number. An entry of size 0 claims no
   cluster, whatever it names, and a number is only ever written into an entry that claims
   none: a file's first cluster reaches the device before its size does, a file made empty
   loses its size before its cluster, a new directory's entry is saved whole before it
   counts, and a deleted entry's old cluster is cleared before its slot is used again.
   Each is a write and a flush of its own. What stands behind a directory's end never
   comes back when the end moves. The volume's dirty flag is set while mounted for writing
   and cleared by `unmount()`, so a volume that was not unmounted says so (`was_dirty()`;
   `fsck.fat` reports it): FAT[1]'s clean-shutdown bit on FAT16 and FAT32, and on FAT12,
   which has none, bit 0 of the boot sector's `BS_Reserved1` (byte 37), where Windows NT
   and Linux keep theirs.
6. **A volume found dirty is not written until it is repaired.** A chain into a free
   cluster is one allocation away from a cross-link (the next file takes the cluster, and
   the file's next append writes into it), so a writable mount of a dirty volume sets
   `needs_repair()`, and every write (`open` with create or truncate, `write`, `truncate`,
   `mkdir`, `remove`, `rename`) fails with `needs_repair` until `fat::repair()` succeeds.
   Reads work throughout. Repair walks the tree as the checker does and fixes what it
   finds: a chain that reaches a free, bad, out-of-range or already reached cluster is
   ended before it (the size then cut to the chain, or the entry's first cluster cleared
   when that one is unusable), a size the chain cannot hold is cut, orphan long-name
   entries are deleted, the entry changes are synced before lost clusters are freed (so a
   cut during repair never leaves a freed cluster named), FAT copies are rewritten from
   the active one, and FSInfo's count is recomputed. Then the volume takes writes, and
   `unmount()` clears the dirty flag. Repair refuses (`corrupt`, `unsupported`) a volume
   whose root chain starts in an unusable cluster or whose tree is deeper than
   `max_check_depth`: it stays readable and refuses writes. It leaves a wrong `..` (which
   a power cut never makes) as the checker reports it. The sweeps below check, after every
   cut, that repair leaves a clean volume and that writes after it (removes, then a file
   that reuses what they freed) keep it so.
7. **FSInfo is a hint.** Its free count is not trusted on a dirty volume, and a count of
   zero never refuses an allocation: the FAT is scanned, and `no_space` comes only from
   a scan that found nothing. One that cannot be read is written anew by a repair, for
   which the volume asks.
8. **Repair decides whose a cluster is before it changes anything.** Two entries on one
   cluster come from damage or from another system's writes, and from a power cut under
   this library only as the two names of a renamed file, which say the same, so that a
   repair after one leaves nothing undecided. A file proves its
   clusters when its chain ends and has as many as its size needs; a directory, which has
   no size, when its first cluster begins with a `.` and a `..` that name itself and its
   parent; and either only in a directory that proves its own. An entry that proves
   nothing is cut before a cluster that another proves, wherever the two stand in the
   tree, so a wrong first cluster, size or link costs no other file anything. Two entries
   that prove one cluster with the same first cluster and size are one file under two
   names: the one found first keeps it, the other is left empty (a directory's second
   entry is deleted), and that one may be the older. Two whose claims differ cannot be
   told apart: repair changes nothing and fails with `corrupt`, and
   `repair_report::undecided` counts the collisions. With `repair_options` the caller
   settles both cases: `shared_clusters::copy` gives the file found second clusters of its
   own with the same bytes, before anything else is changed, and every file stays as it
   could be read; `empty` empties it, for a volume without room. Only two directories stay
   undecided. A `repair_note` names each file changed. Of entries that prove nothing the
   one found first keeps a cluster. A FAT32 root keeps its chain against any entry. A
   repair that fails leaves the volume refusing writes and marked dirty, also one mounted
   clean.

9. **A `sync()` that succeeds is true, whatever failed before it** (decision 0241). After
   a flush that failed, every sector that the cache still has is written again, data
   first. The call fails with `io`, and the next `sync()` is a full try. File data that
   had left the cache (runs, evicted sectors) cannot be written again: then every change,
   `sync()` and `unmount()` fail with `writes_lost`, and nothing more is written, until
   `abandon()` and a new mount, which asks for a repair. Reads go on. A device whose
   completed writes last without a flush (`volatile_cache` false) loses nothing.
10. **The disk says dirty while the volume takes writes.** An `unmount()` that fails at
    its last step, clearing the flag, leaves everything safe and the volume `read_only`:
    unmount again, or `abandon()`. A repair writes and flushes the flag before it changes
    anything, unless its mount has.
11. **A rename that is cut leaves the old name, the new one, or both, never neither**, and
    one that returned is durable. The new entry is written whole into a slot that still
    says deleted; then one byte makes it count, which a torn write leaves old or new; then
    one byte deletes the old entry. A `sync()` follows each. Before them the slots of a
    long name are marked as parts of one, unless they have been that: a torn part would
    else be read as a file with a senseless name. For the same reason a name removed
    before is off the disk before its slots are used. With both names the repair empties
    the one that it finds second (of a directory it deletes that entry). So a program that
    renames looks for both names after a cut, and goes on with the one that has bytes. An
    empty file can keep both. When a failed request breaks a rename off once the disk may
    have the second name, the volume asks for a repair (`needs_repair()`); before that the
    new entry is taken back.
12. **A file made by `create()` and a directory made by `mkdir()` have their whole name or
    are not there,** by the same way. A file that `open` makes can be left under its short
    name (`NOTES~1.TXT`) when a cut tears the sector, or an empty file with a senseless
    name beside it: that saves a `sync()` or two.
13. **A volume that writes never reads from a copy, and a volume that reads from a copy
    never writes.** Many drives give no torn sector back at all, but fail its reads until
    it is written again. FAT has a second copy of its table, and FAT32 one of its boot
    sector (sector 6). A copy can be old, and what stands there can be another system's by
    now, so it is a help to read and no reason to write.
    - *While the volume takes writes*, a read that fails is `io`, and is not tried again:
      the next read could be of another card.
    - *Without its boot sector* `mount()` fails with `reads_copy`. *Without a sector of
      the first FAT* it succeeds, and a file whose clusters only the second one knows is
      not given: `reads_copy`. All other files are read as always.
    - *`mount_from_copies()`* mounts to be read only, by whatever the copies say
      (`reads_copy()`, `geometry().from_backup`). No option makes such a volume write.
      After a lost sector 0 the two FATs have to agree on a file, since only that sector
      says which one is in use.
    - *A repair* reads both FATs before it writes anything, and leaves a lost sector of
      the first one alone unless the second is what a cut of a `sync()` leaves: no more
      sectors differ than one `sync()` writes, no cluster leads to another one than in the
      first, and by the second FAT alone every file has its clusters and shares none. When
      the volume says that it was put away, no cut explains the loss, and the second FAT
      has to be exact: no difference, no chain that is too long, no cluster without a
      file, and FSInfo's count. Then the sector is written from there and read back, and
      the report names each file that only the second FAT could place. Else `repair()`
      fails with `reads_copy`, and the volume is as it was. A sector that stays bad is
      `io`. With `most_proven` a caller that nobody has asked leaves out the proof on a
      large volume.
    - *No repair writes the boot sector from its copy*: nothing on a disk without it
      proves whose the disk is by now. `repair_from_copies()`, which mounts and repairs in
      one call, refuses with `reads_copy` too. Copy the files off, then format.
    - *The mark that the volume is in use* goes into the first sector of both FATs. A
      mount reads the second one before it writes the first, and one that was lost is
      written by a repair before anything else, so two cuts in a row do not take both.

### Ownership and frames

The volume owns its sector cache (the caller's span, which must outlive the volume) and
lends one sector at a time to the device, awaiting each request. File data moves through
the cache, except for two or more whole neighbouring sectors, which go between the device
and the caller's lease in one request ("Limits and frames"). Operations are not
cancellable, must not run concurrently on one volume (there is no lock), and each must
finish before the volume is destroyed. A `fat::file` is a plain value (first cluster,
size, entry position): two handles writing one file, or a handle kept across `remove` or
`rename` of its file, are not supported (the volume cannot see them). A handle or cursor
of an earlier mount is refused (`invalid_argument`; after 32,768 mounts of one volume
object it fits again), and so is every call on a volume that is not mounted. `open` with
`write = false` gives a handle whose writes fail with `read_only`. No allocation;
coroutine frames come from the default pool (the deepest chain is a path lookup: `open`,
`locate`, `find`, `search`, `load`, `sector`, `victim`, `sync`, `write_back`, the device's
awaiter; `search` holds a scan state with a UTF-16 name of 520 bytes).

Work on cached sectors is done by plain functions; a coroutine is awaited only to bring a
sector in, which suspends on the device. Where symmetric transfer is not a tail call
(GCC at `-O0`), every awaited task that completes at once nests a frame on the stack
until something suspends, so a loop that awaited per cached slot overflowed the stack
on a directory of a few thousand slots.

## Limits and frames

- Sector size: the device's block size, 512 to 4096 bytes; clusters up to 64 KiB (32 KiB
  when formatting).
- Files up to 4 GiB - 1 bytes (`too_large`); names up to 255 UTF-16 units; paths of any
  length (no `.` or `..` components: `invalid_name`).
- A directory has at most 65536 entries, as the specification says. One more is
  `no_space`. What stands behind them on a damaged or foreign volume is not read
  (`corrupt`), but `check` and `repair` read it.
- Names compare without case by the volume's last template argument: `ascii_letters` (the
  default, A to Z alone) or `all_letters`, by the table of `vtr/core/upcase.hpp`, which is
  exFAT's and Windows'. A letter that needs two UTF-16 units has one case there.
- `free_bytes()` reads the whole FAT once a mount: on FAT32 of 32 GB with 32 KiB clusters
  4 MB, about 0.2 s from a card that reads 20 MB/s. With 64 KB of memory for it that is 64
  requests, without memory 8,192 of a sector, which takes most cards some seconds.
- Short names are generated `BASIS~N`, with a number that no name of the directory has.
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
- Creating a file takes a write and a flush at its `sync()` when its slot in the directory
  is clean. A slot whose deleted entry still names a cluster costs one more of each, once.
- A new file with a long name reads its directory two or three times, however many of the
  names there begin alike: with 100, 300, 1000 and 5000 recordings in a directory, an
  `append` that makes one more reads 141, 417, 1349 and 6717 sectors of 512 bytes.
- A file's first bytes, a new directory and a truncation to 0 cost a write and a flush
  more at their `sync()` than the order of guarantee 1 alone would. Up to eight new files
  synced together share it, and a ninth makes a `sync()` by itself. An append costs
  nothing more.
- Without a cluster size, `format` takes the one that the specification's tables
  (`DskTableFAT16`, `DskTableFAT32`) give for the volume's size, as `mkfs.fat` does, or
  the nearest that fits the type: on a card of 32 GB 16 KiB, two FATs of 8 MB each, and
  488 KB of bitmap and some 49,600 reads to repair it empty. FAT12 gets the smallest that
  fits.
- A repair of a card of 128 GB with 32 KiB clusters, full of files of 4 GB, takes 976 KB
  of bitmap and some 218,000 reads, most of one sector: a minute or more on many cards.
  When a sector of the FAT is lost, the proof of point 13 takes some 98,000 more. A mount
  does none of this (3 reads).
- Format takes a power-of-two cluster size up to 128 sectors, a media byte of 0xF0 or
  0xF8 to 0xFF, and a FAT12/16 root of at least one entry (`invalid_argument`).
- The cache holds at least 4 sectors (`static_assert`), the most a step needs at the same
  time (`detail::sectors_a_step`): an allocation the FAT sectors of two entries, each of
  which may straddle two sectors on FAT12; a directory's next slot three (such an entry
  and the slot's own); every other step one entry's or one sector. A step that lacks one
  is run again after the load, and `block::slot_to_reuse` keeps the sectors it has, so
  four loads are enough whatever the volume holds. The FAT's copies are written from one
  slot, and checked one sector at a time.
- The checker needs a bitmap of `check_bitmap_words(layout)` words (a bit a cluster:
  reached), a repair `repair_bitmap_words(layout)` (a second bit: proved); both walk
  directories to depth `max_check_depth` (32). A repair walks the tree twice, and up to
  eight times more when entries share first clusters; with more than eight clusters shared
  so it changes nothing (point 8). One that copies or empties files starts again after
  each eight of them. A copy finds its clusters among the free ones only: lost clusters
  are given back after it, so it can fail with `no_space` on a volume that has those.
- An operation's frames take up to 4.9 KB at once with GCC 14 in a debug build, and up to
  3.7 KB with an optimizing Clang 20 (`examples/fat_cost.cpp`). A repair takes 7 and 10
  KB. No frame of a lookup holds a long name but the scan's, which has it in UTF-16;
  `stat` and `next(cursor)` return one, 1.1 KB twice, and `next(cursor, entry)` does not.
  Clang would make one frame of a call and what it calls, so the coroutines that ask the
  device or run once are kept apart (`noinline`; `tests/frames.json` holds the budgets).

### Size

What a program links, in bytes, over the same program with the device alone (Clang 20,
`-O2`, x86-64, `--gc-sections`, over `block::memory_device`), as
`tools/footprint/size_table.py fat` measures it (within 2 % or 256 bytes, by the test
`fat_size_table`). Each further device type is a volume's code once more, but for the work
on names, which a program has once.

| the program | code | constants |
|---|---|---|
| mounts, makes and writes a file, unmounts | 88,880 | 2,308 |
| and calls `mkdir` | +6,672 | +96 |
| or lists a directory | +2,288 | +16 |
| or calls `remove` | +6,160 | +96 |
| takes `all_letters`, not `ascii_letters` | +224 | +728 |

The table of capitals is linked with `all_letters` only.

## Known hazards

- **A torn directory sector**: a power cut that leaves one sector part old and part new,
  which a card may or may not rule out, can mix the bytes of the size being written: a
  file that grew or shrank comes back with a wrong one, 0 at worst, and a plain `repair()`
  frees the clusters past it, those that an earlier `sync()` had made durable too,
  counting them in `tails` and `tail_bytes`. `repair_options::keep_tails` keeps them, and
  the bytes of appends that were never synced with them: nothing on the volume tells the
  two apart. A size that needs as many clusters as the chain has shows no trace at all.
  `research/fat-torn-sector/torn_sector.cpp` shows it, and how often.
- **A sector that cannot be read and has no copy is gone** (point 13), with what stood in
  it: a directory's, with the entries of every file there, also those that a cut write of
  one of them did not mean to touch; a file's own data; and the boot sector of FAT12 and
  FAT16. FAT12 keeps its dirty mark there and writes it at each mount and unmount, so a
  cut in that moment can cost the volume on a drive that does not give a torn sector back.
  On a drive whose sectors have 4096 bytes, and which reports blocks of 512, a cut write
  takes its seven neighbours too. A volume that begins at a multiple of 8 blocks, as most
  do, then has FAT32's boot sector, FSInfo (1) and the backup (6) in one sector of the
  disk: a cut while FSInfo is written can cost the volume, as it can with FAT12 and FAT16,
  whose boot sector lies beside the first FAT. Where the disk reports its blocks as 4096
  bytes, a volume has sectors of that size and its backup is six of them away.
- **An old backup boot sector can speak for a disk that is no longer FAT32's**, when
  sector 0 cannot be read. `mount_from_copies()` then shows the files of the old volume,
  as far as both its FATs still agree, and their bytes can be another system's by now. It
  writes nothing, and no repair takes such a disk.
- **A name behind a lost sector of a directory may be a deleted file's.** After
  `mount_from_copies()` the sector that is gone may have held the directory's end, and
  what stands behind an end is what was there before. `entry_info::may_be_deleted` says
  so; the bytes of such a file can be another one's.
- **A second FAT that is old in one sector can pass for the first** (point 13), when that
  very sector of the first FAT is lost, everything else fits, and each file there still
  has a chain of the right length, of clusters that no other file has. It takes another
  system that wrote one FAT and not the other: a file it moved, a defragmenter's work,
  then reads as what stands in its old place, and a repair makes that so. Systems that
  mark a volume while they use it leave the same mark as this library's cut.
- **Other systems may believe an entry of size 0.** After a power cut a new file can stand
  there without a size and name a cluster of another one. This library and a repair take
  no notice of the name; a system that writes to the card without a check first may append
  to the other file's cluster. Repair the volume before another system writes to it.
- **A dirty volume is read-only until repaired** (guarantee 6): a composition that
  mounts for writing checks `needs_repair()` and runs `fat::repair()`. A FAT32 volume
  whose root chain runs into a free cluster (damage, not a power cut) needs it too. Until
  the repair such a mount writes nothing, not even the mark.
- **Two sound entries that claim one cluster differently stop a repair** (`corrupt`,
  point 8). Every file stays readable and no write is taken until a repair with
  `shared_clusters::copy` or `empty`. One of the two files then holds the other's bytes:
  the notes give the name of the one that was changed, not which of the two is right.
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
  that nobody wrote to it, and nothing tells.
- **A failed operation can leave clusters that no file has**: a `mkdir`, `write`,
  `truncate`, `remove` or an `open` that empties, which a device error or a refused
  coroutine frame (`out_of_space`) broke off; or a chain longer than its file. They cost
  room and no data; `fat::repair()` gives them back, also on a volume that does not ask
  for one.
- **Two handles to one file** (or a handle to a removed or renamed file) can corrupt the
  volume; the API does not track open files.
- **Short-name generation is quadratic** in the number of similar names in a directory.
- **A caller's loop of awaits that complete at once grows the stack** in a build whose
  compiler makes no tail call of them ("Ownership and frames"). GCC 14 with
  AddressSanitizer at `-O1` is one: 3000 writes of a byte in one coroutine, with no
  `sync()` between them, overflow it.

## Not supported

exFAT (a separate library, `exfat`), FAT32 FSVer other than 0.0, moving a directory into
another one (`rename` gives it a new name where it is), a `rename` over a file that
exists, timestamps from a clock (the composition sets one date and time with `set_time()`,
which a mount keeps; access dates are not updated), setting or clearing the read-only mark
(a file that has it is not written), OEM code pages (short
names with bytes above 0x7F are shown as stored), the volume label after formatting, TRIM.

## Verification

- `fat_test`: every operation on each FAT type, each kind of damage found and repaired,
  the order of writes, and interop both ways with `mkfs.fat`, mtools and `fsck.fat -n` (a
  skip without them). `fat_cache_test`: a cache full of dirty sectors.
- `fat_directory_test` (2 cases): a directory's limit, met by a loop and by a full one.
- `fat_names_test` (6 cases): which spellings are one name, by both rules, a rename
  between them, names of every length and size of character read back, and the number that
  a short name gets, with the reads that it takes in a directory of a thousand files.
- `fat_space_test` (4 cases): `free_bytes()` against the checker's count on each FAT type,
  while files come and go, after another system's change, and after a failed request.
- `fat_crash_test`: a power cut at every write of a workload (every second on FAT32), with
  lost, torn and reordered writes. `fat_run_test`: data in runs of sectors, and a cut at
  each write of one.
- `fat_torn_test`: torn directory sectors in two shapes, thousands of draws each: reused
  slots, new, emptied and rewritten files, directories, sizes, a repair and a format cut
  short; and what each of these costs in writes and flushes.
- `fat_claims_test`: whose a cluster is (point 8 of "Crash consistency"), and each option
  of a repair.
- `fat_rename_test` (13 cases): points 11 and 12, with a cut at each write of six renames,
  of `create()` and of `mkdir()` and the sector torn; and a removal cut in the same way.
- `fat_step_test` (2 cases): each operation broken off at each of its steps, by a refused
  frame and by a failed request: no other file's bytes, a mount that can be repeated.
- `fat_flush_test` (14 cases): points 9 and 10. Each write and flush of nine changes, a
  mount and an unmount fails in turn; what is then called saved survives a power cut, and
  a cut in the next try costs no other file.
- `fat_unreadable_test` (8 cases): point 13. Cuts on a drive that cannot read what they
  tore, found by `sim::search`; each sector with a copy bad for a while and for good.
- `fat_copies_test` (16 cases): point 13, what a copy must not do: an old one, one that a
  PC left, one that does not know which FAT is in use, and each sign of the proof missing;
  two cuts in a row. `fat_lost_directory_test` (7 cases): what `mount_from_copies()` reads
  beside a lost sector of a directory.
- `fat_unmounted_test` (3 cases): each call on a volume that is not mounted.
  `fat_stack_test` (1 case): a file ten times as long takes no more stack.
- `fat_fuzz`: random volumes; every call ends, none reaches past the last sector.
  `fat_repair_fuzz`: damaged ones, whose untouched files a repair leaves as they were
  (which those are is tested by `fat_repair_check_test`).
- The examples of [USAGE.md](USAGE.md), each compared with its expected output.
- Per-test evidence: `tests/README.md`; mutations: `tests/mutations.json`; the frames'
  budgets, which `fat_frames` checks: `tests/frames.json`.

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

`fat_bench_counts` holds the instructions of each case within 5 %
(`benchmarks/counts.json`).

On QEMU's NVMe (kvm-x86_64, `storage_demo_uefi`, three runs, a load of 2) 64 KiB of a file
take 112 to 138 µs to write and 83 to 97 µs to read; one request of that size takes 104 to
109 µs. One sector a request, they took 8.1 to 9.0 ms.
