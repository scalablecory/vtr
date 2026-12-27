# partition tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/storage/partition/tests/mutations.json`).

## partition_test

`tests/partition_test.cpp`:

- CRC-32 and GUID byte order; a GPT at 512- and 4096-byte blocks.
- A damaged primary header or entry array read from the backup, and both damaged
  refused.
- Every header field with a correct CRC but a wrong value refused (signature, revision,
  size, MyLBA, usable range, entry array position and size); entries outside the range,
  reversed or overlapping refused; more partitions than the table holds counted.
- MBR primary and logical partitions; bad MBRs, EBRs outside their partition, and EBR
  loops (with and without a partition in the EBR) refused; a logical partition over the
  next EBR and a GPT usable range over the backup header refused.
- FAT32 and exFAT boot sectors with boot code read as `kind::none`, a damaged one still
  refused; a failing device.
- Two sound GPT copies with other partitions are said to differ, and a damaged copy is not.
- `build_gpt` refuses a type of zeros, a partition that is reversed, outside the usable
  range by one block or overlapping by one, and then leaves the image alone; `build_mbr`
  keeps a disk's boot code and clears a volume's boot sector.
- Each error has a text of its own, and a value that is no error has "unknown error"; one
  that is thrown keeps its text and gets the right `errc`.
- `identify` (`partition_identify_test.cpp`): each kind of disk; a GPT whose block 0 or
  first copy is gone; one changed bit at both ends of each place that it reads, and beside
  them; disks of 1 to 2070 blocks, none read twice; how much it reads at once; a failed
  read.
- sgdisk's GPT and sfdisk's MBR read, and sgdisk accepting ours (`sgdisk -v`; a skip
  without the tools).

The EBR forward-only mutation survived until the test gained a loop through an EBR
holding no partition.

## partition_format_test

`tests/partition_format_test.cpp`: each place that `find_data` reads, and the edges of it;
`look` with several questions, a short read, a buffer that is too small and a disk that is
exchanged for one of another size; whole volumes and those of which a part is gone; each
foreign mark at the place that its system's documents give; the first two writes of a
format torn at each byte.

## partition_disk_test

`tests/partition_disk_test.cpp`, for `make_table`, `open` and names:

- The table, its places, numbers and block 0, with blocks of 512 and 4096 bytes.
- Each refusal, with the disk's bytes and its count of writes afterwards: another table,
  sizes, types; one byte anywhere; a program in an empty old table; a foreign mark after a
  format was begun; one other byte in a block 0 that was begun.
- A cut at each write and flush on four kinds of new disks, and a second one at each write
  of the next call. After both, the third call finishes and `open` finds the partition.
  Between them the disk has no table, or the whole one.
- Each step of block 0 torn at bytes chosen by hand, from either side: a cut draws its
  bytes, and might miss the one place that matters.
- Each request failed, and the task destroyed at every third one, also on linux-asan.
- `sfdisk --verify`, `sgdisk -v` and `blkid -p` accepted an image of the made table
  (2026-12-27, by hand).

`tests/partition_repair_test.cpp`, for `repair`: either copy with a changed bit at each
kind of place or wholly gone, again bit for bit what it was; 8 strange bytes in a block
and 9; a start program at 8 KiB; copies that differ or are both damaged; tables of 4, 128
and 256 entries; a cut at each write. A block that cannot be read, each of seven, is
written anew; a disk that reads nothing from any request on is not written to; a sound
copy whose array lies where the other one belongs stays.

## partition_prepare_test

`tests/partition_prepare_test.cpp`: two cuts on one disk, the first at each write and the
second at each write of the next call, where a torn sector of one block or of eight cannot
be read until it is written: after the third call the partition is there with what the
program wrote into it. The same on a finished table whose first sector has gone bad: the
disk is again what it was, byte for byte, with what was saved since. The same on disks
whose format was begun and that have an old volume, a start program or another table
behind the mark. What a first sector that cannot be read does not permit, with no write; a
card that has another table since, with 0 to 4 failed requests and with a bad block 0.

## partition_disk_fuzz

`fuzz/disk_check.hpp` has the input's form and what is asked: a refusal writes nothing;
bytes in the partition stay unless block 0 or a blank disk permits; what returns has done
its work; and a failed read permits nothing that a disk without one refuses.
`partition_fuzz_check_test` plants a call for each of these that is wrong.

## partition_fuzz

Random disks (up to 128 blocks, sizes biased so headers can point past the data); every
partition returned lies inside the disk, and `identify` finds a table where `read_table`
finds one or a damaged one, and nowhere else. Seeds: a GPT made by sgdisk and an MBR with
logical partitions made by sfdisk.
