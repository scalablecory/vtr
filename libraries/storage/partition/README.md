# partition

Status: experimental (0.1.0). Decisions 0051 and 0267.

Names: target `vtr::partition`, include `<vtr/partition/...>`, namespace `vtr::partition`.

Partition tables read from any `io::block_device`: GPT (UEFI 2.10 section 5, both
headers and their entry arrays, CRC-32 checked) and MBR (primary partitions and the
logical ones of an extended partition's EBR chain). A partition found is a block range;
`block::slice` turns it into a device a file system mounts. [USAGE.md](USAGE.md) shows it
in use.

- `vtr/partition/partition.hpp`: the sans-I/O parsers `parse_mbr`, `parse_gpt_header`,
  `parse_gpt_entry` over byte spans, and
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

Untrusted input: disk contents (MBR, EBR, GPT), fuzzed by `partition_fuzz`.

Footprint gate: `partition_footprint`, `m1_footprint_uefi`.

## Files

Header-only.

- `include/vtr/partition/partition.hpp`: `guid`, `error`, the MBR and GPT structures,
  `partition_info` and `table`; the parsers' and `read_table`'s declarations and
  contracts.
- `include/vtr/partition/detail/partition_impl.hpp`: the bodies of the parsers and of
  `read_table` with its readers.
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

## Known hazards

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
  the exception then leaves `read_table` before the second copy is tried. Wrap it in
  `io::legacy_block_device`.

## Not supported

Writing tables to a device (build.hpp writes into memory), repairing a damaged header
from the other, BSD disklabels, Apple partition maps, hybrid-MBR partitions, CHS
addressing (LBA fields only), GPT revisions 2 and later.

## Verification

- `partition_test` (33 cases): GPT at 512- and 4096-byte blocks, the backup taken for a
  damaged primary, every header field and entry rule refused when wrong, MBR primary and
  logical partitions, EBR chains outside their partition or looping refused, FAT and exFAT
  boot sectors read as unpartitioned, a failing device, copies that differ, what the
  builders refuse and clear, and interop with sgdisk and sfdisk (a skip without the
  tools). For `identify`: each kind, a bit in and beside every place that it reads, disks
  of 1 to 2070 blocks, and a failed read.
- `partition_format_test` (31 cases): each place that `find_data` reads, and the edges of
  it; `look` with several questions, a short read, a buffer that is too small and a disk
  that is exchanged for one of another size; whole volumes and those of which a part is
  gone; each foreign mark at the place that its system's documents give; the first two
  writes of a format torn at each byte.
- `whose_disk_test` (`tests/interoperability/whose_disk.cpp`): a table, a FAT volume and an
  exFAT volume, each written over each other, whole and cut at every write; at most one
  owner is found.
- `partition_fuzz`: random disks; every partition returned lies inside the disk, and
  `identify`, `first_block_says` and `read_table` agree on what is there. A disk that
  `find_data` calls blank is; after `begin_format` its mark is there, and no other one.
- Per-test evidence: `tests/README.md`; mutation specs, each killed by the test it names:
  `tests/mutations.json`.

## Benchmarks

`partition_bench`: reading a 128-entry GPT with both headers through the simulated
device; parsing one header. No numbers are recorded yet; they go here, with the
machine and its load, when `partition_bench` is first run on a quiet machine.
