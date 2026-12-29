# Changelog: exfat

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New: `volume::take_unsafe()`, what a failed flush may have lost of the bitmap, the FAT
  and directories, for who abandons the volume then, and `volume::write_again()`, with
  which the next `sync()` writes it once more.
  Usage guide unchanged: a program that calls `sync()` again does not need it.
- Fixed: a card that was switched off while it saved did not open any more when the drive
  could not read the sector being written: sector 0, or one of the allocation bitmap.
  `repair()` writes the bitmap's sector again.
- Changed: `mount()` fails with the new `error::reads_copy` when only the backup boot
  region can be used. It mounted such a volume for writing, by a copy that can be of files
  that are gone, and did not say on the disk that it was in use. A backup with two FATs is
  `unsupported`.
- New: `volume::mount_from_copies()`, to be read only, `volume::reads_copy()` and
  `repair_from_copies()`. A volume that writes never reads from a copy, and a volume that
  reads from a copy never writes: no repair writes the main boot region from the backup,
  since nothing proves whose the disk is by now. `mount_from_copies()` also passes over a
  lost sector of a directory, or of the FAT that says how one goes on: one of the root's
  put every file of the card out of reach. `entry_info::may_be_deleted` marks the names
  behind it. New hazard: "A name behind a lost sector of a directory may be a deleted
  file's".
- Changed: every call on a volume that is not mounted fails with `invalid_argument`.
  `open()` named another cause, and after an `unmount()` some answered from the cache.
- Fixed: in a build without tail calls (GCC at `-O0` and `-Og`) a check, a repair and a
  write took stack by the volume's or the file's length: their loops started a coroutine
  for each cluster.
- Fixed: a repair looks whether the disk is the one that was mounted before it writes.
- New hazards: "An old backup boot region can speak for a disk that is no longer exFAT's"
  and "A disk that says yes to a flush and does nothing".
- Changed: a mount for writing sets PercentInUse to "not available" (3.1.18), as nobody
  counts it. New: `check_report::bad_boot_regions` counts one that cannot be read. New
  hazard: "A sector that cannot be read and has no copy is gone".
- Changed: `exfat_cost` and its usage guide give the frame bytes with `VTR_ASYNC_FRAMES` (on
  in Linux's presets, `cmake/vtr.cmake`): each frame's header is 16 bytes larger.
- Fixed: `read()` past the valid data of a file whose damaged length needs more clusters
  than the volume has gives `corrupt`. It gave zeros to that length, up to 2^64 bytes, so
  a program that read to the end did not come back.
- Changed: during `format` the first sector has a mark behind the fields of the volume,
  and no signature, by which a format that was cut at any byte is known (decision 0267).
  What another system could find its data by is ended first. That takes some writes, reads
  and flushes more.
  Usage guide unchanged: `format` is called as before, and erases as before.
- New: `volume::open_existing(path, write)`, `open()` without the code that makes and cuts
  files.
  Usage guide unchanged: it is for a library that has to stay small, not for a first use.
- New: `volume::free_bytes()`, the free space, counted.
- New: `next(cursor, entry)`, into an object of the caller's.
- `format` writes the up-case table that the specification recommends, as other systems
  do, where it wrote one for ASCII and Latin-1: on a volume made here `ПРИВЕТ` is
  `привет`.
- `open`, `mkdir` and `rename` need 6 KB of coroutine frames at most, where they took up
  to 22 KB. `entry_info` has a base `entry_record`, everything but the name; `slots` is a
  `set_places`, read by index, and no array. `name.hpp`: `new_name_size(name)` in place of
  `valid_name(units)`, and `name_hash` takes one unit at a time.
- New: `exfat::drive` (`vtr/exfat/drive.hpp`), a card or a disk with its volume in one
  object: `append`, `keep` and `load` find, mount and repair by themselves (library
  `drive`, decision 0245). The guide has `exfat_drive.cpp` in place of `exfat_keep.cpp`,
  which did a part of it by hand.
- Fixed: a writable mount that asks for a repair, because the bitmap calls a cluster of the
  bitmap, the up-case table or the root free, wrote VolumeDirty all the same. It writes
  nothing now, and `repair()` writes the mark.
- New: `domain_of` and `to_errc`, for a caller that throws an `error`.
- Fixed: a `sync()` after a failed one could report success for lost data. What the volume
  still has is now written again; when it no longer has all of it, changes, `sync()` and
  `unmount()` fail with the new `error::writes_lost` until another mount
  (`writes_lost()`, `abandon()`, `other_flush_failed()`; decision 0241). Hazard: after a
  failed flush, anything read may be gone.
- Fixed: after an `unmount()` that failed while it cleared VolumeDirty, or a repair after
  such a mount, a volume could take writes while the disk called it clean. The first now
  leaves it `read_only`, and a repair writes the flag.
- Fixed: `write()` and `sync()` on a volume that was unmounted reported success and wrote
  nothing. They, and handles of an earlier mount, give `invalid_argument`.
- New: `error.hpp`, with `describe(error)`, a text for each error.
- With an optimizing Clang an operation takes at most 22 KB of coroutine frames at once,
  not 58, so a board with 64 KB can repair a card: nine coroutines are no longer part of
  their callers' frames. A sector that is not cached takes two frames from the pool for
  it.
- A usage guide, `USAGE.md`, with a first program, a card as it comes, and a recorder that
  keeps its records through power cuts. Its examples replace `exfat_example`.
- Fixed: a `rename`, or a `create` or `mkdir` in a directory that had to grow, which a
  device error or a refused coroutine frame broke off, could leave a file under two names
  on a volume that went on taking writes; removing one of them gave the other's clusters
  to the next file. The second name is taken back, or `needs_repair()` is set, and
  `repair()` needs no remount. Hazards: a failed operation can leave the volume read-only
  until a repair; a failed operation can leave clusters that no file has.
- Fixed: a `mount()` whose coroutine frame was refused could not be called again
  (`invalid_argument`). It marks the volume dirty as its last step, so one that fails
  before leaves it clean.
- `mkdir` and a growing directory look for the entries before they take a cluster.
- Fixed: `mount()` took the backup boot region also when sector 0 was another file
  system's, a partition table or zeros, so a card that something else had formatted could
  mount as the old exFAT volume, for writing too. It fails with `not_exfat` unless sector
  0 still has exFAT's name. Hazard: a device whose sector 0 is not exFAT's does not mount
  from its backup boot region.
- `repair()` brings back a file or directory whose entry set a torn sector left with a
  wrong checksum, with every synced byte and an end that is not sure; it deleted the set
  and freed its clusters. `repair_report::recovered` and `notes` count such sets, and a
  `repair_note` names each. Hazards: a torn directory sector hides the file being changed
  in it until a repair; a file that a repair brought back can hold another file's bytes at
  its end, a deleted one's too.
- Looking up a name whose entry set is there and damaged fails with `corrupt`, not
  `not_found`, `dir_cursor::damaged` counts such sets in a listing, and a directory that
  holds one is not removed as empty.
- Fixed: entry sets that a power cut left behind a directory's end came back when new
  files moved the end, and named clusters that other files had by then.
- Fixed: `format` cut short over an exFAT volume left the old boot region over new
  contents, a volume that mounted and was damaged. The old boot sectors lose their
  signature first, and a format makes two flushes, and one for each old boot sector,
  instead of one.
- Fixed: a file marked read-only could be written and truncated.
- `set_time()` holds over a mount (`mount_options::time` is 0 by default), and takes a
  `calendar_time`, which it refuses when exFAT cannot write it.
- A lookup leaves an entry set at the first entry that shows another name, before it sums
  the set or makes its name UTF-8. What it finds is unchanged.
- The search for a free cluster tests 64 bits of the bitmap at a time.
- Fixed: `repair()` deleted an unknown entry of type 80h by clearing its InUse bit, which
  gives 00h, the end of the directory: every entry after it was gone. It is written 01h.
- Fixed: `repair()` took two directories with one first cluster for one directory that
  grew, whatever their names, so a directory damaged to start where a sound one does could
  cost the sound one. Two with different lengths are one only with one name in one place.
  Both found with `exfat_repair_fuzz`, a new target.
- A program that calls `check()` and not `repair()` no longer links the repair's code:
  which of the two `checker` is for is a template argument.
- Fixed, since the first version: a write that filled the cache with dirty sectors failed
  with `corrupt`, its data written and its size not, when the file's entry set crosses a
  sector (a long name): the set's sectors pushed each other out. The cache now keeps the
  sectors used last (`block::slot_to_reuse`; `exfat` depends on `block`).
- `read` and `write` move two or more whole neighbouring sectors between the device and
  the caller's lease in one request, not one sector at a time through the cache. File data
  can so reach the device before `sync()`, as evicted data already could; the order
  against the bitmap, the FAT and the directory is unchanged.
- Fixed: `repair()` deleted the sound files that a file with a wrong length ran into. It
  now decides whose each such cluster is before it changes anything, cuts the file that
  does not prove its claim, and changes nothing when it cannot tell
  (`repair_report::undecided`). It needs `repair_bitmap_words()` words of bitmap, twice
  what it took. A repair that fails leaves the volume refusing writes and marked dirty.
  Hazards: two files that claim one cluster alike stop a repair; a wrong length that runs
  only into free or lost clusters is not cut back.
- Fixed: `check()` called an empty file with a first cluster clean, and `repair()` deleted
  it; it is a `size_mismatches`, and loses the cluster only.
- Fixed: `repair()` deleted a file whose length was more clusters than the volume has; it
  now cuts the length to the file's chain, or to its valid data length when it has none.
  A length within a cluster of 2^64 passed `check()` uncounted, its cluster count wrapped
  to 0. Hazard: a contiguous file with both lengths past the volume stops a repair.
- The bodies of `volume` move to `detail/exfat_impl.hpp`, `exfat_table_impl.hpp` and
  `exfat_dir_impl.hpp` (a pure move: `exfat.hpp` keeps the declarations and their
  contracts).
- The tests, fuzzer, example and benchmark run on `block::legacy::memory_device` (13j E8
  Block devices: the block devices throw their failures; exFAT keeps the old form until
  13j's E9).
- exFAT 8.2's critical primaries: a mount fails with `unsupported` when the root holds a
  critical primary entry this library does not know; `check_report::invalid_directories`
  counts the subdirectories holding a critical primary other than a file, and repair()
  deletes such entries (and their secondaries, as orphans). The directory scans moved to
  `detail/scan.hpp` and the checker's to `detail/check_scan.hpp`. A test now covers a
  growing directory's set copied into its parent.
- check() and repair() agree on secondary entries outside a file's set, through one
  classification (exFAT 6.3.2, 8.2): an unknown benign primary's SecondaryCount
  secondaries are its set, kept and not counted (check() counted them as orphans while
  repair() kept them, so a repaired volume never checked clean); a secondary past that
  count, or after a bitmap, up-case or label entry (which have no SecondaryCount), is an
  orphan that repair() now deletes. The checker's tests moved to `exfat_check_test`, with
  the shared helpers in `tests/harness.hpp`.
- The fuzz target gives the checker a bitmap of exactly the volume's size, on the heap,
  so ASan reports a cluster number used as an index past it (the checker range-checks
  each before the bitmap; no such read was found).
- New (decision 0051): exFAT read and write over any `io::block_device`: the allocation
  bitmap, the up-case table (read compressed or not, its checksum checked), boot-region,
  entry-set and name-hash checksums, contiguous (NoFatChain) files and FAT chains, valid
  data length, rename; format; a read-only consistency checker; ordered metadata writes
  with documented crash guarantees. Known hazards: a dirty volume is read-only until
  repaired, two handles to one file, a torn directory sector loses the entry set being
  changed in it.
- Phase 12 storage review (2026-12-11): `exfat::repair()`, and a volume found dirty (or
  with a system cluster the bitmap calls free) refuses writes with `needs_repair` until
  it succeeds, so the two names a cut rename leaves cannot become a cross-link (P12S-2,
  P12S-20); the checker counts two sets sharing a first cluster as a cross-link and
  drops `duplicates` (P12S-3); a read past 2^32 clusters is `corrupt` (P12S-22).
