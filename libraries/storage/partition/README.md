# partition

Status: experimental (0.1.0). Decisions 0051, 0267 and 0272.

Names: target `vtr::partition`, include `<vtr/partition/...>`, namespace `vtr::partition`.

Partition tables of any `io::block_device`: GPT (UEFI 2.10 section 5, both headers and
their entry arrays, CRC-32 checked), read, made and repaired, and MBR (primary partitions
and the logical ones of an extended partition's EBR chain), read. A partition is a block
range; `block::slice` turns it into a device a file system mounts. [USAGE.md](USAGE.md)
shows it in use.

For a program that wants a place of its own on a disk:

- `vtr/partition/disk.hpp`: `make_table(disk, parts, chance)` on a new disk, with a
  function as the last argument that writes what each partition has to hold at first;
  `open(disk, "settings")`, a partition as a disk of its own; `repair(disk)`, a damaged
  copy of the table from the sound one; `read_table(disk)` and `identify(disk)`, what is
  there; and `erase_whole_disk(disk, parts, chance)`, which takes a disk with something on
  it. Any disk, no wrapper, no
  memory to lend, and every failure is thrown.

For a program that lists disks, writes images, or is a file system:

- `vtr/partition/partition.hpp`: the sans-I/O parsers `parse_mbr`, `parse_gpt_header`,
  `parse_gpt_entry` over byte spans; `table::find(name)`, and of a partition `on(disk)`,
  `name_text()` and `type_name()`; and
  `read_table<MaxPartitions = 16>(device, scratch)`, a coroutine returning a `table` (kind
  none, mbr or gpt; the partitions; `dropped`; `primary` and `backup`, what is with each
  copy of a GPT: sound, damaged, unreadable or foreign; the disk GUID or MBR signature);
  `describe(error)`, a text for each error, with `domain_of` and `to_errc` for a caller
  that throws one.
- `vtr/partition/identify.hpp`: `identify(device, scratch)`, what a disk seems to hold (a
  table, the rest of one, a FAT, exFAT or NTFS volume, nothing known, something else),
  with a text for each. For a message to a person, not for a decision to format.
  `volume_in(block)` says the same of the first block of one volume, and
  `first_block_says(block, blocks)` what a disk's first block was before it lost its mark.
- For a program that is about to write over a disk (decision 0267): `find_data`, whether
  one is blank; `is_whole_volume`, whether the volume that block 0 names is there;
  `find_foreign_mark`, whether another system's mark is; and `begin_format`, the first
  writes of a format, after which a power cut leaves the old disk or one that
  `has_format_mark` knows. Each of the first three is also a `search` for `look()`, which
  reads for a question that is a plain function: a program that asks several has one
  reader.
- `vtr/partition/crc32.hpp`: the CRC-32 GPT uses (IEEE 802.3, reflected).
- `vtr/partition/build.hpp`: `build_gpt` and `build_mbr` write a table into an image (for
  tests, examples and image tools; not needed to read).

Untrusted input: disk contents (MBR, EBR, GPT), fuzzed by `partition_fuzz` and `partition_disk_fuzz`.

Footprint gate: `partition_footprint`, `m1_footprint_uefi`.

## Files

Header-only.

- `include/vtr/partition/partition.hpp`: `guid`, `error`, the MBR and GPT structures,
  `partition_info` and `table`; the parsers' and `read_table`'s declarations and
  contracts.
- `include/vtr/partition/detail/partition_impl.hpp`: the bodies of the parsers and of
  `read_table` with its readers.
- `include/vtr/partition/detail/names.hpp`: names between UTF-8 and a table's UTF-16, and
  the texts of the types.
- `include/vtr/partition/disk.hpp`: `make_table`, `open`, `repair`, `read_table`,
  `erase_whole_disk`, `disk_error` with its texts.
- `include/vtr/partition/detail/disk_access.hpp`: how those read a disk, and the bodies of
  `open` and `read_table`.
- `include/vtr/partition/detail/make_table.hpp`: what permits a table to be made, the
  order of its writes, and their code.
- `include/vtr/partition/detail/repair_table.hpp`: the same for `repair`.
- `include/vtr/partition/identify.hpp`: `contents`, its texts, `identify` and
  `volume_in`.
- `include/vtr/partition/crc32.hpp`: the CRC-32 GPT uses, which is `core`'s.
- `include/vtr/partition/build.hpp`: `build_gpt` and `build_mbr`.
- `include/vtr/partition/look.hpp`: `look`, the reader of the next three, and `search`.
- `include/vtr/partition/find_data.hpp`: `find_data`, and the places it reads.
- `include/vtr/partition/whole_volume.hpp`: `is_whole_volume`, for FAT, exFAT and NTFS.
- `include/vtr/partition/foreign_marks.hpp`: the list of other systems' marks, and
  `find_foreign_mark`.
- `include/vtr/partition/begin_format.hpp`: `begin_format`, and the mark that a format
  leaves in block 0 until its end.
- `tests/sparse_disk.hpp`: a disk of any size, of which only the written blocks take
  memory.

### What is accepted

- LBA 0 without the 0x55AA signature, or an MBR with no entries: `kind::none` (an
  unpartitioned disk; a file system may start at LBA 0). So is a sector that fails the
  MBR checks but is a volume boot record: a jump (EB xx 90 or E9) then "EXFAT   " or
  "NTFS    ", or a sane BIOS parameter block (bytes per sector 512 to 4096, sectors per
  cluster a power of two, reserved sectors and FATs nonzero, a valid media byte). FAT
  and exFAT boot code lies where MBR entries would be, so formatters' boot sectors
  (ours, mkfs.fat's, Windows') would otherwise be read as a bad MBR.
- A protective MBR (an entry of type 0xEE) means GPT, and the GPT must be valid: a disk
  whose two GPT headers are both unusable is `bad_crc` or the like, never read as the
  MBR's partitions. A hybrid MBR's other entries are ignored.
- GPT header: signature, revision 1.x, header size 92 to a block, header CRC, MyLBA,
  usable range inside the disk and ordered and covering neither header, the entry array
  outside the usable range,
  entry size 128 * 2^n, at most 1 MiB of entries, the array's CRC. The primary is used
  when valid; else the backup (at the primary's AlternateLBA, or the last block).
- GPT entries: unused ones skipped; a used one inside the usable range, first <= last,
  overlapping no other. Those past `MaxPartitions` are compared with the kept ones and not
  with one another: what is given overlaps nothing, and two dropped ones may.
- MBR: status 0x00 or 0x80, each partition inside the disk, no overlaps; an extended
  partition's EBR chain followed forward only, each EBR and logical partition inside the
  extended partition, a logical partition ending before the next EBR, at most
  `max_logical` (64) links.

## Ownership, cancellation, allocation

`read_table` takes one caller lease of at least one block as its only buffer and gives
it back cleared; the table is returned by value (`MaxPartitions` entries). Reads are
awaited one at a time; there is no cancellation (destroying the coroutine while a read
is in flight abandons the read, and the device releases the lease's buffer, decision
0011). No allocation; coroutine frames: `read_table`'s and one child per GPT header read,
from the default pool. `identify` is the same with one frame; it reads up to 68 blocks, as
many at once as the lease and the device take.

The calls of `disk.hpp` take pages from `alloc::pages` for the time of the call, up to 132
KiB and at least one for each of three buffers, and give them back. The disk only ever has
those pages, so a task may be destroyed on its way. Frames are larger than elsewhere: a
table of 32 partitions is 4.3 KB, and `make_table` keeps about 1 KB more for its plan.

### Errors

Every failure of `disk.hpp` is thrown, with a text for a person (`disk_error`):

- `state_conflict`: the disk is not as the call needs it: something is on it, it has
  another table, no partition or more than one has the name, two copies differ, something
  lies where a damaged copy was. Nothing was written.
- `malformed_data`: no copy of the table is sound (`partition::error`), or `open` found
  the first one damaged, which `repair` mends.
- `invalid_argument` and `out_of_space`: names or sizes that no table can have, or that do
  not fit on the disk. Nothing was written. Without a page of memory: `no_buffer_space`.
- `io_failure`: from the disk; from `open` for a first copy that could not be read, which
  `repair` writes anew; from `make_table` for a disk whose beginning cannot be read and
  that is not blank. When a write failed, the same call made again goes on.
- What the program's own `prepare` throws in `make_table`. The next call does it again.

`copied_disk` in `detail/disk_access.hpp` is where the disk's exceptions become the codes
that this library's readers want, and `raise_failure` makes them exceptions again.

### What a power cut leaves

- In `make_table`: the disk as it was, or one that the same call knows as its own and
  finishes, or the whole table. Before that nobody finds a partition or a volume on it. A
  `vtr::drive` refuses the disk while its block 0 has the new entry and not yet the
  55AAh, since that is also how a table looks that lost its mark (`lost_table`). The
  program that made it goes on with it. What `prepare` wrote is there with the table.
- In `erase_whole_disk`: the old table, a part of its block 0, or as above. The person has
  to say it again; `make_table` goes on with it only where the disk says that it may.
- In `repair`: the sound copy as it was, and the other one damaged or mended.

Many a drive cannot read a sector that was being written when the power went, until it is
written again. `make_table` and `repair` finish there too, when the drive says
`io_failure` for that sector; one that never answers (`timed_out`) is not taken for torn,
and the call throws it. When that sector is the first one, `open` and `repair` throw what
the drive throws; `make_table` with the same partitions writes it anew, and the first
copy, from the second one, and touches no partition. A program that wants other sizes than
the card has gets `other_sizes` and then does not open such a card.

### Size

What each call adds to a program that already writes, reads and flushes a disk in one line
(`block`), in bytes (clang-20 `-O2`, x86-64, `--gc-sections`, over
`block::simulated_disk`), as `tools/footprint/size_table.py partition` measures it (within
2 % or 256 bytes, by the test `partition_size_table`):

| the program | code | constants |
|---|---|---|
| calls `open()` | 20,608 | 3,704 |
| and calls `make_table()` | +40,912 | +868 |
| which prepares its partitions | +3,152 | +0 |
| or calls `repair()` too | +1,456 | +16 |
| calls `open()` and `erase_whole_disk()` | +40,912 | +868 |
| calls `read_table(disk)` alone | 16,464 | 1,948 |
| calls `read_table(disk, buffer)` alone | 12,432 | 1,224 |

`make_table()` and `erase_whole_disk()` are the same code, and a program that has the one
gets the other for its call. A type of `prepare` or of disk has nearly all of it once
more.

### What other systems show of a partition for a program's data

`type_guid::program_data` is a type of our own, 92EC014F-2CF7-4272-AA7C-B2D9AD91DEB0. This
is from documents and sources, and **none of it was tried**:

- **Windows** gives drive letters only to partitions of its own data type
  ([Microsoft](https://learn.microsoft.com/en-us/windows/win32/api/winioctl/ns-winioctl-partition_information_gpt)),
  so this one gets none.
- **Linux** makes a device for each partition whose type is not zeros
  (`block/partitions/efi.c`) and mounts nothing by itself that has no file system.
- **An Android phone** makes volumes of the types for Windows' and Linux' data only. When
  it finds none on a card, it calls the card unsupported and offers to set it up. Whoever
  taps that erases the card.

## Known hazards

- **A phone may offer to erase the card** that a device keeps its settings on (above). A
  device whose card people take out says so on its label or in its manual.
- **Most cards that are sold are not blank.** They have a FAT or exFAT volume, and
  `make_table` refuses them. A device needs a way for a person to say that it may go
  (`erase_whole_disk`), once for each card.
- **`make_table` takes a disk that a cut format left**, also one of another program that
  uses this library's mark. The mark is only there while somebody's format of the whole
  disk was under way. What a tool has written since behind block 0, and that is in no list
  of `foreign_marks.hpp`, is lost: a start program at 8 KiB, for one.
- **What was on the disk before can still be read** in a new partition, behind its first
  MiB, also after `erase_whole_disk`. A log that looks for its own end finds its records
  from before. Give each record the partition's number (`partition_info::unique`, another
  one in each new table), or write over the whole partition in `prepare`.
- **A partition stays open when the card is exchanged.** What `open` gave has no mark of
  its card. A device refuses each request after an exchange until somebody looks for the
  new card, and every call of `disk.hpp` does. From then on the old partition writes to
  the new card. Drop it when a request fails with `not_found`, `closed` or
  `not_connected`.
- **An old second copy can come back.** On a card that had this program's table and was
  given an MBR or a volume since, the second copy may still be there. While block 0 can be
  read, `make_table` refuses such a card. When block 0 has gone bad for good, it refuses
  only if block 1 can be read and is no longer the old table's. An MBR alone leaves the
  old table in block 1, and one bad sector of 4096 bytes takes both blocks. The card then
  looks like one of the program's own whose first sector was torn: it gets the old table
  back, and the program writes where the new owner's data are.
- **An erase that was cut off may have done nothing.** Until `erase_whole_disk` has
  returned, the old partitions can still be there, and `make_table` on the program's own
  card then succeeds with the old settings in them. So a device that is reset before it
  is given away says "done" only after `erase_whole_disk` has returned.
- **A disk that a cut format left, with a bad block at the mark of another system,** is
  written over. Such a mark is what tells that somebody has used the disk since, and a
  block that can never be read has none.
- **A drive may refuse one block of a bad sector.** Where the drive's own sectors have
  4096 bytes and its blocks 512, `make_table` and `repair` write blocks 2 to 7 before
  block 0. A drive that has to read the sector for that, and cannot, may fail the write.
  Then both throw `io_failure` each time. No simulated disk does this, and no real drive
  was tried.
- **No table found does not mean an empty disk.** `kind::none` is also the answer for a
  file system without a table, and for a disk with a whole GPT of which only block 0 was
  erased. Never format a disk because of it. `identify` tells these apart, but its
  `nothing_known` is no permission either: it reads 68 blocks of the disk.
- **`identify` believes a boot sector.** What it calls a FAT, exFAT or NTFS volume may be the
  boot sector alone. A disk with another file system can be a `lost_table` when a GPT was on
  it before: many formatters leave its second copy.
- **The second copy of a GPT may be lost without a word.** On a disk that was copied to a
  larger one it is no longer in the last block. `backup` is `sound` as long as the first
  copy, which says where it is, can be read. After that there is an error, or the table
  that the larger disk had before.
- **The second copy may be an old one.** `copies_differ` says so while both can be read.
  When `primary` is not `sound`, which one failed read is enough for, there is nothing to
  compare with, and the partitions may be those of an earlier table: do not write by them.
- **`find_data` can call a disk blank that is not.** Data that lies only between the
  places it reads is not seen (`find_data.hpp` has them). A disk of up to 34 MiB is read
  whole.
- **No foreign mark is no proof.** `find_foreign_mark` knows the systems of its list, and
  `is_whole_volume` says that a volume holds together, not that it is still in use.
- **A new table over an old disk can leave two owners.** A power cut within the writes can
  leave a part of the old disk beside the new table, and both are found. Write zeros over
  block 0 and flush before anything of the table goes on the disk (`build.hpp` gives the
  whole order).
- **A disk whose failed reads throw** (`io::block_device` as it is today) compiles, and
  the exception then leaves `read_table(device, scratch)` before the second copy is tried.
  Use `read_table(disk)` of `disk.hpp`, or wrap the disk in `io::legacy_block_device`.

## Not supported

Changing a table that is there (a partition more, another size); making or repairing an
MBR on a disk (`build_mbr` writes into memory); bringing back a GPT whose block 0 can be
read and is wrong, since a person may have wiped it (`read_table` does not find the
partitions then); a `repair` that puts right a copy in
which more than 8 bytes of a block are wrong (`read_table` finds the partitions); tables
with over 32 partitions in `open` and `make_table`; BSD disklabels, Apple partition maps,
hybrid-MBR partitions, CHS addressing (LBA fields only), GPT revisions 2 and later.

## Verification

- `partition_test` (33 cases): the parsers, `read_table`, the builders and `identify`, with
  sgdisk and sfdisk as peers (a skip without the tools).
- `partition_format_test` (31 cases): `find_data`, `look`, whole volumes, foreign marks,
  and the first two writes of a format torn at each byte.
- `partition_disk_test` (35 cases): what `make_table` and `repair` refuse; a cut at each
  write, and a second one at each write of the next call; what `open` finds and says.
- `partition_prepare_test` (8 cases): the same cuts where a torn sector cannot be read.
- `whose_disk_test` (`tests/interoperability/whose_disk.cpp`): a table, a FAT volume and an
  exFAT volume, each written over each other, whole and cut at every write; at most one
  owner is found.
- `partition_fuzz`: random disks; every partition returned lies inside the disk, and
  `identify`, `first_block_says` and `read_table` agree on what is there. A disk that
  `find_data` calls blank is; after `begin_format` its mark is there, and no other one.
- `partition_disk_fuzz`: `make_table` and `repair` on bent disks refuse without a write or
  do what they say. `partition_fuzz_check_test` (2 cases) plants the faults that it finds.
- Per-test evidence: `tests/README.md`; mutation specs, each killed by the test it names:
  `tests/mutations.json`.

## Benchmarks

`partition_bench`: reading a 128-entry GPT with both headers through the simulated
device; parsing one header. No numbers are recorded yet; they go here, with the
machine and its load, when `partition_bench` is first run on a quiet machine.
