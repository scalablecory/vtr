# exfat tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/storage/exfat/tests/mutations.json`),
each killed by the test it names. A check telling duplicate sets from cross-links was
dropped: the two are one hazard (two sets naming one chain are reported as a cross-link).
`harness.hpp` holds what the test binaries share: the disk, the volume helpers that
run each operation to completion, format, the clean-report check and seeded contents.

## exfat_test

`tests/exfat_test.cpp`:

- Names (UTF-8 and UTF-16 both ways, malformed input, valid names), the name hash, the
  set and boot checksums and the fields they skip; the up-case table (decompressed across
  a split, the mappings, overflow).
- Boot sectors with each field out of range refused; format at two sizes and with 4 KiB
  sectors, mounted clean with the label; mount refusals (not exFAT, a second mount, an
  up-case table with a bad checksum, too little up-case room); a damaged main boot region
  mounted from the backup (nothing written) and both damaged refused; the
  backup of a device whose sector 0 is FAT's, NTFS's, a partition table or zeros refused;
  VolumeDirty set while mounted, cleared by unmount, kept once found.
- Files (long names, case-insensitive lookup in ASCII and Latin-1, reads at offsets,
  overwrite, append, a zero-filled gap, truncate down, to a cluster boundary, up past the
  valid data length and to zero, open modes, invalid and 255-unit names, remove giving
  the clusters back) with 512-byte and 4 KiB clusters, again with a four-sector cache.
- A file growing in place when the next cluster is free (even with the allocator's next
  pick elsewhere); contiguous files becoming chains when interleaved, a chain truncated
  in the middle; sets within one sector.
- Directories (nesting, growth past a cluster, the root growing, listing, `not_empty`,
  `not_dir`, `is_dir`); a directory growing when its parent has no room for a copy of its
  set (updated in place), and with room (its set copied to new entries, the old one
  deleted); rename (same directory, a change of case, across directories
  with a directory's contents, onto an existing name, into itself).
- No space leaving the volume unchanged (the conversion to a chain undone); a failing
  device and a read-only mount; three flushes per sync.

## exfat_check_test

`tests/exfat_check_test.cpp`:

- The checker finding a lost cluster, a cluster in use marked free, a bad set checksum, a
  bad name hash, a cross-link, two entries for one file (a cross-link too), a chain
  longer than the length, a chain out of range, a valid data length past the length,
  orphan secondary entries; `repair()` leaving each clean from a new mount.
- Secondary entries outside a file's set (exFAT 6.3.2, 7.3, 7.10, 8.2): an unknown benign
  primary (0xBE) with its four secondaries is clean and kept byte for byte by repair (the
  shape `exfat_fuzz` found check and repair disagreeing on); a secondary past a TexFAT
  padding entry's SecondaryCount, after the root's label (whose byte 1 is a character
  count), or after an unused entry is one orphan, and repair deletes it alone.
- Critical primaries (exFAT 8.2): an unknown one in the root (0x80, 0x84, 0x9F) fails the
  mount with `unsupported`, a volume GUID there mounts clean; a label in a subdirectory,
  or two unknown critical primaries there (one with a secondary), make one invalid
  directory, and repair deletes them (with the secondary as an orphan), its files kept,
  also those after an entry of type 0x80, which clearing its InUse bit would make the end
  mark.
- A system cluster the bitmap calls free needing repair before writes; a chain loop read
  without a hang, a contiguous file running off the volume read as `corrupt`, a read past
  2^32 clusters `corrupt`.
- Lengths: one past the volume is cut to the chain or the valid data length; both past it
  stop the repair; an empty file with a first cluster loses the cluster.
- Whose a cluster is: a contiguous file whose length runs into others (its valid data
  length right, or wrong too with free clusters in reach; found before the others or after
  them) is cut to its own clusters and every other file reads back whole, with fourteen
  sets behind it as well; a set that starts inside another file, or on the bitmap, is
  deleted; two sound-looking claims, and two unsound ones, change no byte past the boot
  regions, refuse writes and leave the volume dirty; a collision inside a directory whose
  own cluster is contested is seen; a looping chain and a directory holding itself end; a
  file made a directory at a longer directory's first cluster changes nothing.
- With exfatprogs: eight volumes (sound, both kinds of length past the volume, a length
  into other files, a set starting inside another file, two names, an empty file with a
  cluster) that `fsck.exfat -n` and `check()` judge alike before `repair()`, and that
  `fsck.exfat -n` calls clean after it.

### Interop

A skip without exfatprogs: images made by `mkfs.exfat` (8 MiB with a label, 512-byte
clusters with a volume GUID entry, 40 MiB with 1 KiB clusters) mounted with their full
up-case table (874 mappings, checked), checked clean, then written by this library
(Greek and Cyrillic names compared through their table, a directory, a chain, a gap, a
grown file, a rename, the root grown, a remove) and checked by `fsck.exfat -n` (clean,
exit 0) and mounted again; this library's format (three variants) checked by
`fsck.exfat -n`.

### Crash consistency

The guarantees in the README's "Crash consistency": a workload of creates, appends (a
file growing in place, then as a chain), a new directory with twelve entries, a
truncate, a remove, an overwrite and a rename across directories, with a power cut at
every one of its writes with 512-byte clusters (a four-sector cache, three fault draws
each, and a sixteen-sector one, two), and at every second with 4 KiB clusters (lost, torn
and reordered unflushed writes). After each: the volume mounts, found dirty and refusing
writes; at most one cross-link, and then two sets naming one chain (both names of the
renamed file, or a growing directory's two sets); no cluster in use marked free, at most
one torn link, no bad boot region; the three untouched files read back exactly; a file synced
before the cut reads back exactly. Then `repair()`: clean, never both names, every file
the workload touched absent or holding bytes of one of its versions (one that a
`repair_note` names may be longer: point 9); then the other name
and two files removed and a file written into what they freed: clean, every file intact.
`VTR_CRASH_DRAWS=16` multiplies the draws for a soak.

One recorded sweep: 329 cuts with 512-byte clusters, all mounted, 153 clean, 161 with
lost clusters, 37 with a length mismatch, 6 with a bad entry set, 23 with two sets naming
one chain (4 of them the renamed file), 176 changed by repair; 59 cuts with 4 KiB
clusters, 16 clean, 43 with lost clusters. The sweep is what showed that a directory's
set updated in place loses the directory when its sector tears (a synced file below it
vanished), hence the copy of point 3 of the guarantees.

A rename cut at every write, eight seeds each: the file keeps at least one name with its
bytes; a cross-link only when both names remain; repaired, the file has one name, and
removing the other and writing a new file into what that freed leaves it intact.

### Write order

On a write-through device cut at every write (a write is durable when issued, so the cut
shows the issue order), on a volume whose only free clusters hold old bytes that look
like file entries: a directory grown into such a cluster never lists them (nor names a
chain or a cluster the FAT and bitmap do not yet hold), and a file removed or truncated
to 0 never names the bytes of the new file that reuses its clusters in the same sync.

## exfat_unreadable_test

`tests/exfat_unreadable_test.cpp`: what a cut tore cannot be read until it is written again
(`memory_device::torn_blocks_fail`), with sectors of 512 and of 4096 bytes. `sim::search`
looks for an evening after which a camera's card does not open, has lost a photo whose
`sync()` had returned, takes a photo without saying on the disk that it is in use, or
cannot take the next one: 300 seeds each; 200 each in which the camera is switched off
four nights in a row while it repairs; 200 on a card whose main boot region is damaged or
stays unreadable. In the end both boot regions say the same but for VolumeFlags and
PercentInUse. Single cases: a bitmap that stays bad (read only, with `io`), both regions
unreadable (`io`), and a backup with two FATs (`unsupported`).

A card opened from its second boot region refuses a plain repair with nothing written, and
the search then asks for the repair by name.

Not covered, and why: a torn directory, FAT or data sector (exFAT has no copy: "Known
hazards").

## exfat_copies_test

`tests/exfat_copies_test.cpp`: what the second boot region must never do. A disk that
became another system's keeps every byte; a first region that failed once is not written
over; a card that was changed for another during a repair is not written; and a repair
asked for by name writes sector 0 back as it was on a whole card, and nothing on one whose
bitmap calls the files' clusters free. With the bitmap's own cluster free the card does
not mount. A sector 0 that stays bad when it is written leaves every other sector alone.

## exfat_mend_test

`tests/exfat_mend_test.cpp`, on images damaged field by field without a new checksum:

- A lookup: `corrupt` for a name whose set is damaged (also as a directory in a path, and
  for remove, create, mkdir and both names of a rename), `not_found` for the names beside
  it, and the sound set of two with one name; a listing counts the damaged sets; a
  directory that holds only one is not removed as empty.
- A file with a chain and one without, with lengths in the last cluster, past it, 2^40 and
  all ones: each comes back with its clusters, bounded by the next file's; the counts and
  the notes. Without a chain and before lost clusters, no more than the length needs; with
  one, clusters that the length does not need stay; length 0 is an empty file.
- A chain that goes on into another file, a free cluster, none, or itself ends before it.
- A first cluster that is another file's (its first or a later one), free or out of range:
  the set is deleted and named; none: an empty file; two torn sets with one first cluster:
  the first has it, and a note without room is counted.
- A set whose NameHash, name or name length is wrong as well is deleted without a note.
- A torn directory in a torn directory, with a torn file in it and one outside; one of one
  and of two clusters, full and not, with a file's data right behind it.
- The read-only mark through `open` and `handle`; the times.

## exfat_step_test

`tests/exfat_step_test.cpp`, with `vtr/allocators/testing/refuse_nth.hpp`: an operation is
run again and again, broken off at its first step, its second and so on: the n-th
coroutine frame refused, the n-th request failed, alone or with all later ones.

- A rename, in a directory with room and in one that has to grow: afterwards the file has
  one name, or the volume asks for a repair, which needs no remount and leaves one. Before
  the cure, frames 21 to 24 (GCC) and requests 2 and 3 (any compiler) left two names on a
  volume that took writes, and the survivor of a `remove` read the next file's bytes.
- The same file grows after the broken-off rename, and the power fails at each write of
  that, eight draws each: a repair finds one name, with every synced byte.
- A mount works when it is called again.
- Every operation: the volume takes a new file (after a repair if it asks for one), no file
  has another's bytes, and `repair()` leaves nothing. What stays, over both ways of a fault
  (steps, repairs asked for, lost, long), `/d` with room or, for the four that add an entry
  set, without:

| Operation | GCC frames | Clang frames | Requests, GCC |
|---|---|---|---|
| create, `/d` full | 90, 8, 36, 0 | 28, 2, 6, 0 | 24, 18, 0, 0 |
| mkdir | 36, 0, 4, 0 | 14, 0, 0, 0 | 2, 0, 0, 0 |
| mkdir, `/d` full | 104, 8, 40, 0 | 32, 2, 6, 0 | 26, 18, 0, 0 |
| mkdir, 255 letters, `/d` full | 170, 16, 102, 22 | 48, 4, 22, 2 | 54, 36, 1, 0 |
| rename | 56, 8, 0, 0 | 22, 2, 0, 0 | 10, 8, 0, 0 |
| rename, `/d` full | 120, 20, 36, 0 | 36, 4, 6, 0 | 34, 28, 0, 0 |
| append | 108, 0, 72, 58 | 32, 0, 12, 8 | 24, 0, 18, 18 |
| truncate, shorter | 70, 0, 32, 34 | 30, 0, 10, 10 | 12, 0, 9, 9 |
| truncate, longer | 120, 0, 86, 72 | 24, 0, 4, 0 | 6, 0, 0, 0 |
| open that empties | 60, 0, 28, 0 | 22, 0, 6, 0 | 8, 0, 6, 0 |
| remove | 54, 0, 28, 0 | 20, 0, 6, 0 | 8, 0, 6, 0 |

`lost`: a cluster that no file has; `long`: a chain longer than its file.

## exfat_flush_test

`tests/exfat_flush_test.cpp`, on `vtr/block/testing/failed_flush.hpp` (decision 0241), with
the smallest cache and on a disk that loses writes in a failed flush and goes on showing
them until the power goes. The sweeps:

| What fails in turn | Runs | Then |
|---|---|---|
| each write and flush of nine changes and their `sync()` | 792 | the change is made again and saved (`writes_lost`: by a new mount, 56 runs), the power goes, and every file is as it was called saved |
| the same, and the power at each write of the next try | 1302 | the volume mounts, a repair finds no more to do, and no other file has changed |
| each write and flush of `unmount()` | 72 | a volume that took another write asks for a repair, one that did not is unmounted again |
| each write and flush of `mount()` | 32 | the second mount takes a file, and the volume asks for a repair after a cut |

For the second, every free cluster held a directory once: a new one that is named before
it is emptied would show old files. Single cases: twenty failed flushes and a good one;
the smallest cache full of sectors that wait; `writes_lost` until another mount; a device
without a cache, which loses nothing; a flush whose answer never came; handles and cursors
of an earlier mount.

## exfat_torn_test

`tests/exfat_torn_test.cpp`, with `vtr/block/testing/torn_writes.hpp`: a write lands with
each byte old or new (`any`), or new up to some byte (`new_prefix`); 2,000 draws a shape,
500 under a sanitizer or without optimization. What the code did before each fix, 5,000
draws (`any`, `new_prefix`):

| Case | Cuts that failed |
|---|---|
| one log appended to: the set torn, the file gone | 184, 552 |
| four logs appended to in one sector: files gone | 869, 2,113 |
| `format` cut over a used volume, of 3,200: it mounts and is not clean | 688, 552 |
| new files, directories, files written anew: another file's cluster named | 0, 0 |

The last row holds because of the set checksum; those three cases guard it, and that the
sets repair() brings back take nothing either.

Where a recovered file ends was chosen by a sweep of its own, one log grown from 240 to 300
bytes, 100 to 400, 500 to 530, 1000 to 1100, 3000 to 5000, 4080 to 4112 and 65,000 to 66,000,
5,000 draws each and shape: 5,164 sets came back, none with fewer bytes than were synced. The
larger length found was the old or the new one in all but 36, and longer than the old one
there.

## exfat_cache_test

`tests/exfat_cache_test.cpp`: a write that fills the cache with dirty data, to a file with
a name of 255 characters, whose entry set takes two sectors or, when it begins in the last
slot of one, three, with 16 slots and with 4: the write succeeds and the volume checks
clean.

## exfat_lookup_test

`tests/exfat_lookup_test.cpp`: a lookup against a listing over 300 damaged directories
(wrong checksums, types, hashes, one name twice), and the search for a free cluster
against one that tests a bit at a time: random bitmaps, and a volume filled over and over.
Names in capitals and small letters of three alphabets on a volume that `format` made.
Names so long that their entries lie in two sectors, over every call that writes entries.

## exfat_space_test

`tests/exfat_space_test.cpp`: `free_bytes()` against the checker's count on nine volumes,
each a cluster smaller, with a file's bits in the cache alone; whole requests; a request
that fails, and the count after it.

## exfat_run_test

`tests/exfat_run_test.cpp`: file data that goes between the device and the caller's buffer
in runs of sectors (the rules themselves are `block_run_test`'s,
`libraries/storage/block`).

- Requests: a 1 MiB file without a chain, with 512-byte and 4 KiB blocks, written, then
  read by a new mount with a cold cache: exactly one for each device limit, with the FAT's
  entries for its clusters overwritten, so none was looked up. A chain: one request for
  each stretch of neighbouring clusters, and for each cluster of a file that has none.
- A cached sector inside a run: a dirty one at the first, a middle and the last sector of
  a read, and two of them, is taken from the cache and still reaches the disk at `sync()`;
  a write replaces clean and dirty copies; a write that fails drops the clean ones and
  keeps the dirty.
- Failures in a later run: a read returns the bytes before it in the lease; a write leaves
  both lengths, and made again through the same handle gives the file.
- What a run does not fit: transfer limits of 1, 3, 8 and 32 blocks; a buffer off the
  device's alignment; a chain that enters a free cluster, a cluster past the volume or an
  early end (the good part, then `corrupt`), or turns back; a file without a chain that
  claims more clusters than it has, or clusters past the volume.
- The valid data length, on a disk whose free sectors hold `0xEE`: a read past it, from
  five lengths, gives zeros and asks the device for the valid sectors alone; a run written
  past it leaves zeros in the gap, also one larger than the cache; one that fails leaves
  it.
- Order: a write cut at every one of its writes, on such a disk, write-through and with a
  volatile cache (8 seeds of lost and reordered writes): the file is what it was or what
  the write made, and no cluster of it is free or shared. Writes that grow the file from
  inside a sector, at one, and inside its last cluster (where the run alone asks for the
  flush); that make it a chain; and past a gap, smaller and larger than the cache.

## exfat_records_test and exfat_clips_test

Each includes a program of the guide and runs its functions on damaged cards.

- `exfat_records_test` (`examples/exfat_power.cpp`): a card of 2 MiB with clusters of
  128 KB, on which a recording of 400 records was deleted. A new one gets a record and a
  `sync()` at a time, and the power goes during write 258, which leaves each unflushed
  write half done. Of the seeds 0 to 7999, 6 end the repaired file with 65,024 bytes of the
  deleted one, which are 127 whole records; the test takes three of them. Checked after a
  start, after another program's repair and then a start, and after a start cut off at each
  of its writes and then another: no record of the deleted one, every synced one.
- `exfat_clips_test` (`examples/exfat_first.cpp`): three clips filmed under one name are
  three files. Two clips with a power cut at every write, four draws of the damage each: a
  clip that has its name is whole, one that was finished is there, and after the repair
  the camera films the next.

## Freestanding

A translation unit instantiating `volume`, `format` and `check` over
`block::memory_device`, compiled with `-ffreestanding -fno-exceptions -fno-rtti` by
g++-14 and clang++-20, needs only `memcpy`, `memset`, `memcmp`, `memmove` and `strlen`
from the C library, plus the platform's panic handler and coroutine-frame allocator (no
`memchr`, `std::terminate` or `__throw_*`). The USB storage demos link it into images
(`platforms/aarch64-kernel/demo/storage_check.hpp`).

## exfat_fuzz

Random volumes on 1 MiB and 2 MiB disks (the first input byte picks), mounted, checked,
walked, every file read, then a file created, written, read, truncated, grown, renamed
and removed and a directory made; every call must end, and once mounted no request may
reach past the volume's last sector (`vtr/block/testing/fenced_device.hpp`). Seeds:
`mkfs.exfat` images and this library's, with files.

## exfat_repair_fuzz

`fuzz/repair_damage.hpp`: a volume with 20 files whose bytes are known (with chains and
without, a valid data length below the length, directories in directories), damaged in up
to 16 steps of five bytes each, then `repair()`. Each file has the list of bytes it rests
on: its entry set, its FAT entries when it has a chain, its bits in the bitmap, and the
same of the directories above it. A file none of whose bytes differs from the sound
image's has to be there byte for byte, under its own set or one that made the same claim,
whether the repair succeeded or gave up. Seeds: `type_80h_deleted` and
`two_directories_one_start` (the two repairs it found that lost files),
`first_cluster_moved`, and the first campaigns' corpus. `exfat_repair_check_test` checks
the harness itself: which files a damage touches, and that a file gone, cut or changed
counts as lost.
