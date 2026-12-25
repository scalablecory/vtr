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

## partition_fuzz

Random disks (up to 128 blocks, sizes biased so headers can point past the data); every
partition returned lies inside the disk, and `identify` finds a table where `read_table`
finds one or a damaged one, and nowhere else. Seeds: a GPT made by sgdisk and an MBR with
logical partitions made by sfdisk.
