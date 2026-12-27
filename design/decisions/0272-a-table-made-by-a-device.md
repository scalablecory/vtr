# 0272: A partition table that a device makes and repairs by itself

- Status: proposed
- Date: 2026-12-27
- Phase: 12m
- Governs: `libraries/storage/partition/`

## Context

A device keeps its settings in a partition of its own. On a new card somebody has to make
the table, and a device without a screen can ask nobody. Until now a program had to lend
memory, wrap the disk, compare names in UTF-16 and write both copies of a GPT by itself,
in an order that a power cut does not break. Hardly anybody gets that order right.

Decision 0267 says what a drive may erase. A table is another case: a drive is told by a
person's press of a button, and this call is made at every start.

## Alternatives

- **Take what a drive takes**, a healthy FAT volume among it. A photo card in the wrong
  device would be lost at its start, without a press of a button.
- **Take only a disk of zeros.** New cards come with bytes of FFh, or with an empty table
  of the old kind.
- **Return whether the table was made.** The caller would have to know what to do with
  "no". Now it is there after the call, or the call throws.
- **Put the 55AAh in first and the entry after it**, or all of block 0 in one write. A
  write can be torn. Then a disk could look like one with an empty old table, and another
  system would offer to use it.
- **Open a partition by the second copy when the first is damaged.** It works until the
  second one is damaged too, and nobody was told. So `open()` throws and names `repair()`.
- **Repair within `open()`.** A read that writes surprises whoever only wanted to look.

## Decision

- **1. What `make_table()` takes**: a blank disk, one with an old table without an entry
  and without a program, both looked through by `find_data()`; and a disk with the mark of
  a format or of a table that was begun, when no other system has left its mark since. All
  else is refused with nothing written. The list, and who else leaves such a disk, stands
  beside the code (`detail/make_table.hpp`).
- **2. A table that is there already is left alone** when it has the names, the sizes, the
  order and the types that were asked for. The numbers of the partitions are not compared.
  Any difference is refused, and the text says which. A new version of a program that
  wants another size does not take the settings away.
- **3. The order of the writes**: the mark of a format in block 0; zeros over the first MiB
  of each partition, unless the disk was found blank; both copies; block 0 with the entry
  and without 55AAh; the 55AAh; and the mark's rest goes. Each step is flushed before the
  next. A cut at any byte leaves the old disk, one that the same call knows as its own, or
  the finished table.
- **4. `repair()` writes a damaged copy from the sound one**, which it never writes to. It
  refuses when both are sound and differ, when one cannot be read, and when a block in the
  damaged one's place has more than 8 bytes that are neither blank nor the copy's: a boot
  loader can lie there.
- **5. Only `erase_whole_disk()` takes a disk with something on it.** Its name says what it
  does, and no text of an error proposes it.
- **6. A type of our own** for a program's data, 92EC014F-2CF7-4272-AA7C-B2D9AD91DEB0. Under
  Windows' type for data it would get a drive letter there, and with it the question
  whether to format it. By their documents and sources, Windows gives such a partition no
  letter, and Linux a device and no mount. An Android phone finds no volume on the card,
  calls it unsupported and offers to set it up, which erases it. No type of our own can
  prevent that; the README warns of it. None of the three was tried.

## Consequences

A device's start is two lines, and a third for the repair. A drive (`vtr::drive`) refuses a
disk that was cut between the entry and the 55AAh, since it takes it for a table that lost
its mark. The device that made it goes on with it.

A disk on which data lies only where `find_data()` does not look is taken for a blank one,
as by a drive.

The first MiB of each partition is written on a disk that was in use. With 32 partitions
that is 32 MiB. Behind it, bytes of the old disk stay in the partition.

A later version could move or enlarge partitions. This one refuses, and the guide says what
a program does then.

## Evidence

`partition_disk_test` and `partition_repair_test.cpp` in it (2026-12-27): a cut at each
write and flush, with lost, reordered and torn writes, on four kinds of new disks and with
blocks of 512 and 4096 bytes; a second cut at each write of the call that goes on; and each
step of block 0 torn at bytes chosen by hand. After each, the same call finishes and the
partition opens. `sfdisk --verify`, `sgdisk -v` and `blkid -p` accept the table that was
made.
