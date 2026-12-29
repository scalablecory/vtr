# Changelog: fat

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New: `volume::take_unsafe()`, what a failed flush may have lost of the FAT and of
  directories, for who abandons the volume then, and `volume::write_again()`, with which
  the next `sync()` writes it once more.
  Usage guide unchanged: a program that calls `sync()` again does not need it.
- Fixed: a card that was switched off while it saved did not open any more when the drive
  could not read the sector being written, although FAT has a second one: of the FAT, or
  of FAT32's boot sector. `repair()` writes a sector of the FAT again when the second one
  is what a cut leaves (`check_report::unreadable`), as it does FSInfo, and says which
  files that was about (`repair_report::files_by_copy`, `names_by_copy`).
- New: `error::reads_copy`, `volume::reads_copy()`, `volume::mount_from_copies()` and
  `repair_from_copies()`. A volume that writes never reads from a copy, and a volume that
  reads from a copy never writes: a file that only the second FAT knows is not given, and
  a volume without its boot sector is only read, by `mount_from_copies()`. No repair
  writes that sector from its copy: nothing proves whose the disk is by now. `repair()`
  has `most_proven`, the size up to which it makes sure of the second FAT.
- New: `mount_from_copies()` passes over a lost sector of a directory, which
  `dir_cursor::damaged` counts, and `entry_info::may_be_deleted` marks the names behind
  it. New hazard: "A name behind a lost sector of a directory may be a deleted file's".
- Changed: every call on a volume that is not mounted fails with `invalid_argument`.
  `open()` said `not_found`, and after an `unmount()` some answered from the cache.
- Fixed: in a build without tail calls (GCC at `-O0` and `-Og`) a repair took stack by the
  length of the longest file: 414 KB for one of 900 clusters.
- Changed: `sync()` writes the second FAT after a flush of the first one, so that no cut
  takes a sector of both: a flush more when the FAT changed, and at mount and unmount.
- New hazards: "A disk that says yes to a flush and does nothing",
  "A sector that cannot be read and has no copy is gone", "An old backup boot
  sector can speak for a disk that is no longer FAT32's" and "A second FAT that is old in
  one sector can pass for the first".
- Changed: `fat_cost`, its usage guide and the README's size table give the bytes with
  `VTR_ASYNC_FRAMES` (on in Linux's presets, `cmake/vtr.cmake`): each frame's header is 16
  bytes larger, and each await enters and leaves its frame.
- Fixed: a new file with a long name read its directory once more for each file there
  whose name begins alike. The thousandth `recording 0001.wav` took 97,683 reads, and
  takes 1,349. A name gets the first free number up to `~16`, and then the one behind the
  largest.
- Changed: `mkdir` takes a write and a flush less.
- Changed: during `format` the first sector has a mark behind the fields of the volume,
  and no signature, by which a format that was cut at any byte is known (decision 0267).
  What another system could find its data by is ended first. That takes some writes, reads
  and flushes more.
  Usage guide unchanged: `format` is called as before, and erases as before.
- New: `volume<D, sectors, all_letters>` finds a name in capitals or small letters of any
  alphabet, as other systems do: `Été.txt` is `éTÉ.txt`. The default knows A to Z.
  Usage guide unchanged: which names are one is the same, and is found with less work.
- New: `volume::open_existing(path, write)`, `open()` without the code that makes and cuts
  files.
  Usage guide unchanged: it is for a library that has to stay small, not for a first use.
- New: `volume::free_bytes()`, the free space, counted.
- New: `next(cursor, entry)`, into an object of the caller's.
- `open`, `mkdir` and `remove` need 5 KB of coroutine frames at most, where they took up
  to 18 KB. `entry_info` has a base `entry_record`, everything but the name. Removed:
  `same_name(u16string_view, u16string_view)`.
- New: `fat::drive` (`vtr/fat/drive.hpp`), a card or a disk with its volume in one object:
  `append`, `keep` and `load` find, mount and repair by themselves (library `drive`,
  decision 0245). The guide's log and station use it, and `fat_keep.cpp` and
  `fat_power.cpp`, which did the same by hand, are gone.
- New: `volume::create(path)`, an empty file that a power cut leaves with its whole name or
  not at all. One that `open` creates can be left under its short name or a senseless one.
- Fixed: a power cut in a `rename()` to a long name could leave an empty file with a
  senseless name, when it tore the sector in a directory slot that was never used before
  or that a short name had.
- Changed: `remove()` deletes a file's short entry first, with a sync of its own, and the
  parts of its long name after it. A power cut that tore the sector could delete the long
  name and leave the file under its short one (`STATIO~1.TXT`).
- Fixed: a FAT32 directory whose chain is a loop was read as often as the volume has
  clusters. A directory now ends at its 65536 entries (`max_dir_entries`): `corrupt` when
  the chain goes on, and `no_space` for one entry more.
- Fixed: a writable mount that asks for a repair for the root's broken chain wrote the
  dirty mark all the same. It writes nothing now, and `repair()` writes the mark.
- Fixed: `format.hpp` did not compile for 32-bit targets under `-Werror=conversion`.
- New: `volume::rename(from, to)`, for a file also into another directory. A power cut leaves
  the old name, the new one or both, and a repair then one file with the bytes and perhaps
  an empty one. A repair no longer refuses a file that has a name in each of two
  directories. Hazard, wider than before: "Two handles to one file" also counts a handle to
  a renamed file.
- New: `domain_of` and `to_errc`, for a caller that throws an `error`.
- Fixed: a `sync()` after a failed one could report success for lost data. What the volume
  still has is now written again; when it no longer has all of it, changes, `sync()` and
  `unmount()` fail with the new `error::writes_lost` until another mount
  (`writes_lost()`, `abandon()`, `other_flush_failed()`; decision 0241). Hazard: after a
  failed flush, anything read may be gone.
- Fixed: after an `unmount()` that failed while it cleared the dirty flag, or a repair after
  such a mount, a volume could take writes while the disk called it clean. The first now
  leaves it `read_only`, and a repair writes the flag.
- Fixed: `write()` and `sync()` on a volume that was unmounted reported success and wrote
  nothing. They, and handles of an earlier mount, give `invalid_argument`. FSInfo is written
  again after its write or flush failed.
- New: `volume::handle(entry)`, a file for an entry that `next()` listed, as in `exfat`. One
  that a program fills in by hand is of no mount, and is refused.
- New: `error.hpp`, with `describe(error)`, a text for each error.
- With an optimizing Clang an operation takes at most 15 KB of coroutine frames at once,
  not 43: seven coroutines are no longer part of their callers' frames. A sector that is not
  cached takes two frames from the pool for it.
- Fixed: a `mount()` whose coroutine frame was refused could not be called again
  (`invalid_argument`). It marks the volume dirty as its last step, so one that fails before
  leaves it clean. Hazard, not new: a failed operation can leave clusters that no file has.
  Usage guide unchanged: what a program calls and what it has to do are the same.
- A usage guide, `USAGE.md`, with six tested examples in the place of `fat_example`: a
  first log, one that goes on after every start and power cut, a reader for real cards,
  settings that survive a power cut, the errors, and what each operation costs.
- Fixed: `format` over an exFAT volume could leave that one's backup boot sector, so that
  `exfat` mounted the old volume over the new one: after a `format` with one FAT and a short
  root directory. The backup now loses its signature before anything is erased.
- Fixed: a power cut that tore a directory sector could mix the number of a new file's or
  directory's first cluster, or of a file being emptied, and so give it another file's;
  the repair could then empty the older one or refuse the volume. The number now reaches
  the device while the entry claims nothing, for one write and flush more a sync with such
  changes; no more for an append. A repair after a power cut leaves nothing undecided.
- Fixed: entries behind a directory's end, which a power cut or another system can leave,
  came back when new files moved the end past them. The slot after the new end is cleared
  first when it is not empty.
- Fixed: `keep_tails` could give a file of size 0 the clusters of another file whose own
  size was wrong. Files of size 0 are now settled last. `check()` no longer walks the chain
  that such an entry names: it counts a size mismatch, and the clusters as lost.
- New hazard: "Other systems may believe an entry of size 0".
- Fixed: a new file in a deleted one's slot could, when a power cut tore the directory
  sector, name the old cluster, which another file had by then; `repair()` could refuse
  such a volume. `open` and `mkdir` now clear the old claim first, in a write and flush
  made only when the slot has one.
- Fixed: a `format` cut short could leave a volume that mounts and is not clean. It now
  takes the old boot sector's signature away first, and writes the new one after
  everything else is durable.
- `repair()` takes `repair_options`: a file that shares clusters with a sound entry gets
  clusters of its own (`shared_clusters::copy`) or is emptied, a chain longer than its
  file's size is kept (`keep_tails`), and a `repair_note` names each file changed. The
  plain repair counts the tails that it frees (`tails`, `tail_bytes`).
- `format` without a cluster size takes the specification's for the volume's size, no
  longer the smallest: on a card of 32 GB two tables of 8 MB, not of 250.
- `set_time()` holds over a mount (`mount_options::date` is 0 by default), and takes a
  `calendar_time`, which it refuses when FAT cannot write it.
- Fixed: a file marked read-only could be written; it now fails with `read_only`. A list
  of a file gave its bytes as names; it now fails with `not_dir`.
- New hazard: "A torn directory sector" can hide synced bytes of the file being changed,
  or make a new file name another's cluster, until a repair with options brings them back.
  The README also states the frames of each operation.
- Fixed: `repair()` let the entry it found first keep a cluster that two claimed, so a
  file with a wrong first cluster or a wrong link could empty or cut a sound file, or
  delete a sound directory. It now decides whose each such cluster is before it changes
  anything, cuts the entry that does not prove its claim, and changes nothing when it
  cannot tell (`corrupt`, `repair_report::undecided`). It needs `repair_bitmap_words()`
  words of bitmap, twice what it took. A repair that fails leaves the volume refusing
  writes and marked dirty. Hazard: two sound entries that claim one cluster differently
  stop a repair. Found with `fat_repair_fuzz`, a new target.
- A program that calls `check()` and not `repair()` no longer links the repair's code:
  which of the two `checker` is for is a template argument. With exFAT's, 16,852 bytes
  less in `kernel_xhci_storage_demo` (qemu-aarch64-kernel).
- Fixed, since the first version: with every cached sector but one dirty, an operation
  that needs two FAT sectors at once (an append whose last and next clusters have their
  entries in different ones, a FAT12 entry across two) read the two in turn without end,
  with a cache of any size. The cache now keeps the sectors used last
  (`block::slot_to_reuse`; `fat` depends on `block`). Found by `fat_fuzz` (seed
  `fat12_full_cache_append`). A cache of 4 slots may write its metadata out more often.
- `read` and `write` move two or more whole neighbouring sectors between the device and
  the caller's lease in one request, not one sector at a time through the cache. File data
  can so reach the device before `sync()`, as evicted data already could; the order
  against the FAT and the directory is unchanged.
- `with_tail` writes the `~k` digits with `charconv::format_integer`: `fat` depends on
  `charconv`.
- The bodies of `volume` move to `detail/fat_impl.hpp`, `fat_table_impl.hpp` and
  `fat_dir_impl.hpp`, and the checker's to `detail/check_impl.hpp` (a pure move: the
  public headers keep the declarations and their contracts).
- The tests, fuzzer, example and benchmark run on `block::legacy::memory_device` (13j E8
  Block devices: the block devices throw their failures; FAT keeps the old form until
  13j's E9).
- `check()` and `repair()` range-check a directory entry's first cluster before they
  look it up in the bitmap: a cluster number past the volume read past the caller's
  bitmap (a heap overflow under ASan; without it, a stray bit could count a cross-link
  instead of a bad chain). The fuzz target's bitmap is now exactly the volume's size, on
  the heap, so ASan sees such an index; seeds `fat16_dir_cluster_past_volume`,
  `fat32_dir_cluster_past_volume`. The crash test's source is `tests/fat_crash_test.cpp`.
- The crash-consistency sweeps are a test of their own, `fat_crash_test`; the helpers
  both tests use are `tests/harness.hpp`.
- A sector past the volume is `corrupt`, never read or written (`sector()`), as exfat
  has it (phase 13h A5): a caller's handle naming
  one (`file::entry.lba`) wrote there. The fuzz target traps on any request past the
  volume (seed `fat12_short_volume`).
- New (decision 0051): FAT12, FAT16 and FAT32 with long file names, read and write, over
  any `io::block_device`; format; a read-only consistency checker; ordered metadata
  writes with documented crash guarantees. Known hazards: a dirty volume is read-only
  until repaired, two handles to one file, short-name generation is quadratic.
- Phase 12 storage review (2026-12-11): `fat::repair()`, and a volume found dirty (or
  with a FAT32 root chain into a free cluster) refuses writes with `needs_repair` until
  it succeeds (P12S-2, P12S-20); FAT12 keeps a dirty flag in `BS_Reserved1`; a FSInfo
  free count of zero no longer refuses allocations (P12S-1); a write whose end wraps
  past 2^64 is `too_large` (P12S-5); format refuses invalid cluster sizes, media bytes
  and labels (P12S-6); truncate of a looping chain is `corrupt` (P12S-21); appends no
  longer walk the chain from its first cluster (P12S-40); the checker reads FSInfo as
  written.
