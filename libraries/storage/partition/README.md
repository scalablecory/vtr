# partition

Status: experimental (0.1.0). Decision 0051 (proposed).

Partition tables read from any `io::block_device`: GPT (UEFI 2.10 section 5, both
headers and their entry arrays, CRC-32 checked) and MBR (primary partitions and the
logical ones of an extended partition's EBR chain). A partition found is a block range;
`block::slice` turns it into a device a file system mounts.

- `vtr/partition/partition.hpp`: the sans-I/O parsers `parse_mbr`, `parse_gpt_header`,
  `parse_gpt_entry` over byte spans, and `read_table<MaxPartitions = 16>(device,
  scratch)`, a coroutine returning a `table` (kind none, mbr or gpt; the partitions;
  `dropped`; `primary_ok` and `backup_ok` for GPT; the disk GUID or MBR signature).
- `vtr/partition/crc32.hpp`: the CRC-32 GPT uses (IEEE 802.3, reflected).
- `vtr/partition/build.hpp`: `build_gpt` and `build_mbr` write a table into an image (for
  tests, examples and image tools; not needed to read).

Example: `examples/partition_example.cpp` (a GPT whose primary header is damaged, read
from the backup).

Untrusted input: disk contents (MBR, EBR chain, GPT headers and entry arrays), fuzzed by `partition_fuzz`
Footprint gate: `partition_footprint`, `m1_footprint_uefi`

## What is accepted

- LBA 0 without the 0x55AA signature, or an MBR with no entries: `kind::none` (an
  unpartitioned disk; a file system may start at LBA 0). So is a sector that fails the
  MBR checks but is a volume boot record: a jump (EB xx 90 or E9) then "EXFAT   " or
  "NTFS    ", or a sane BIOS parameter block (bytes per sector 512 to 4096, sectors per
  cluster a power of two, reserved sectors and FATs nonzero, a valid media byte). FAT
  and exFAT boot code lies where MBR entries would be, so formatters' boot sectors
  (ours, mkfs.fat's, Windows') were read as a bad MBR (review P12S-4).
- A protective MBR (an entry of type 0xEE) means GPT, and the GPT must be valid: a disk
  whose two GPT headers are both unusable is `bad_crc` or the like, never read as the
  MBR's partitions. A hybrid MBR's other entries are ignored.
- GPT header: signature, revision 1.x, header size 92 to a block, header CRC, MyLBA,
  usable range inside the disk and ordered and covering neither header, the entry array
  outside the usable range,
  entry size 128 * 2^n, at most 1 MiB of entries, the array's CRC. The primary is used
  when valid; else the backup (at the primary's AlternateLBA, or the last block).
- GPT entries: unused ones skipped; a used one inside the usable range, first <= last,
  overlapping no other.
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
from the default pool.

## Not supported

Writing tables to a device (build.hpp writes into memory), repairing a damaged header
from the other, BSD disklabels, Apple partition maps, hybrid-MBR partitions, CHS
addressing (LBA fields only), GPT revisions 2 and later.

## Verification

- `partition_test`: CRC-32 and GUID byte order; a GPT at 512- and 4096-byte blocks; a
  damaged primary header or entry array read from the backup, and both damaged refused;
  every header field with a correct CRC but a wrong value refused (signature, revision,
  size, MyLBA, usable range, entry array position and size); entries outside the range,
  reversed or overlapping refused; more partitions than the table holds counted;
  MBR primary and logical partitions; bad MBRs, EBRs outside their partition, and EBR
  loops (with and without a partition in the EBR) refused; a logical partition over the
  next EBR and a GPT usable range over the backup header refused; FAT32 and exFAT boot
  sectors with boot code read as `kind::none`, a damaged one still refused; a failing
  device; sgdisk's GPT and sfdisk's MBR read, and sgdisk
  accepting ours (`sgdisk -v`; a skip without the tools).
- `partition_fuzz`: random disks (up to 128 blocks, sizes biased so headers can point
  past the data); every partition returned lies inside the disk. Seeds: a GPT made by
  sgdisk and an MBR with logical partitions made by sfdisk.
- Mutations (all killed; `tools/mutate.py`): the GPT header CRC check, the entry array
  CRC check, and the EBR chain's forward-only rule (it survived until the test gained a
  loop through an EBR holding no partition).

## Benchmarks

`partition_bench`: reading a 128-entry GPT with both headers through the simulated
device; parsing one header. Not yet measured (the machine was shared with other
sessions' builds).
