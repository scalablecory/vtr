# 0272: A partition table that a device makes and repairs by itself

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-27)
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
- **Let the program write its first contents after `make_table()`.** A cut between the two
  leaves a partition that opens and holds nothing. The program cannot tell that from one
  whose contents were lost, and `vtr::kept` rightly refuses to guess.
- **Take a disk whose first sector cannot be read for a damaged one, for a person.** Many
  a drive leaves a torn sector so until it is written again. On such a
  drive 44 of 180 cuts of a first start would have ended a device's life (Evidence).

## Decision

- **1. What `make_table()` takes**: a blank disk, one with an old table without an entry
  and without a program, both looked through by `find_data()`; and a disk with the mark of
  a format or of a table that was begun, when no other system has left its mark since. A
  first sector that cannot be read counts as blank when nothing is behind it; and when the
  table's second copy is sound and is the wanted table, the start of the disk is written
  anew from it, and no partition. That needs block 1 to be bad too, or to have the first
  copy's header: an old second copy also lies on a card that was given another table
  since. What rests on a block that cannot be read is judged twice before the first write,
  since a loose contact looks the same. All else is refused with nothing written. The
  list, and who else leaves such a disk, stands beside the code (`detail/make_table.hpp`).
- **2. A table that is there already is left alone** when it has the names, the sizes, the
  order and the types that were asked for. The numbers of the partitions are not compared,
  nor the size of a last one for which none was asked. Any difference is refused, and the
  text says which. A new version of a program that wants another size does not take the
  settings away.
- **3. The order of the writes**: the mark of a format in block 0; zeros over the first
  copy's place, but for the disk's first sector, and over the first MiB of each partition;
  the program's contents (item 7); the second copy; the first one; block 0 with the entry
  and without 55AAh; the 55AAh; and the mark's rest goes. Each step is flushed before the
  next. A cut at any byte leaves the old disk, one that the same call knows as its own, or
  the finished table, also where a torn sector of up to 4096 bytes cannot be read. The
  first copy comes last of the two because it can share such a sector with block 0; and a
  block 0 that has the mark is not written before the copies are there, since the mark is
  all that says that the rest may go.
- **4. `repair()` writes a damaged copy from the sound one**, which it never writes to,
  and a block that cannot be read, twice, is damaged. It refuses when both are sound and
  differ, when the place of one lies on the other, and when a block in the damaged one's
  place has more than 8 bytes that are neither blank nor the copy's: a boot loader can lie
  there.
- **5. Only `erase_whole_disk()` takes a disk with something on it.** Its name says what it
  does, and no text of an error proposes it.
- **6. A type of our own** for a program's data, 92EC014F-2CF7-4272-AA7C-B2D9AD91DEB0. Under
  Windows' type for data it would get a drive letter there, and with it the question
  whether to format it. By their documents and sources, Windows gives such a partition no
  letter, and Linux a device and no mount. An Android phone finds no volume on the card,
  calls it unsupported and offers to set it up, which erases it. No type of our own can
  prevent that; the README warns of it. None of the three was tried.
- **7. A program can prepare its partitions.** `make_table()` and `erase_whole_disk()`
  take a function that writes what a new partition has to hold: a format, or the claim of
  a `vtr::kept` value. It runs before the second copy is written. So nobody ever finds the
  partition without it, and a cut within it has all of it done again. A program that gives
  none has no code for it.

## Consequences

A device's start is two lines, and a third for the repair. A drive (`vtr::drive`) refuses a
disk that was cut between the entry and the 55AAh, since it takes it for a table that lost
its mark. The device that made it goes on with it.

A disk on which data lies only where `find_data()` does not look is taken for a blank one,
as by a drive.

The first MiB of each partition is written. With 32 partitions that is 32 MiB. Behind it,
bytes of an old disk stay in the partition.

Most cards that are sold have a FAT or exFAT volume, and are refused: a device needs a way
for a person to say that it may go. New flash without one is blank, 00h or FFh.

A disk with something on it whose format was cut within its first two writes, on a drive
that cannot read the torn sector, is refused by `make_table()`: nothing on it says that it
may go. Who formatted or erased it does so again.

A former card of the device whose blocks 0 and 1 have both gone bad, as one bad sector of
4096 bytes does, gets the device's table back, whatever was written to it since. So does
one whose block 0 alone has gone bad for good, when only an MBR was written since: nothing
that can be read tells it from a finished table with a bad first block. The alternative,
no way out for that device, was held worse than the rare case. A block 0 that can be read
and is wrong is left alone, even when both copies are sound: a person may have wiped it.

An `erase_whole_disk()` that was cut in its first writes may leave the device's own old
table, which `make_table()` then finds in order. The header, the README and the guide say
that nothing is erased until it has returned.

A drive with sectors of 4096 bytes and blocks of 512 may refuse to write one block of a
sector that it cannot read. The healing writes blocks 2 to 7 before block 0 and would
then fail each time. The simulated disk does not do that; it is an open item.

Each call may look for a new card. A partition that was opened on the card before then
writes to the new one, since a `block::slice` has no room for the card's identity, and
every program would pay for one. The header, the README and the guide say so.

A later version could move or enlarge partitions. This one refuses, and the guide says what
a program does then.

## Evidence

`partition_disk_test` and `partition_prepare_test`
(2026-12-27): a cut at each write and flush, with lost, reordered and torn writes, on four
kinds of new disks and with blocks of 512 and 4096 bytes; a second cut at each write of
the call that goes on; and each step of block 0 torn at bytes chosen by hand. After each,
the same call finishes and the partition opens. The same with sectors of one block and of
eight that cannot be read once they were torn, on one disk for both cuts. A fresh reader
had shown that the first version threw for ever after 44 of 180 such cuts, and the second
one after 13 of 1640 on a disk whose format was begun before; that program finds none now
in 16,360. `partition_disk_fuzz` bends disks byte by byte, and holds each against what the
call does without the failed reads.
`sfdisk --verify`, `sgdisk -v` and `blkid -p` accept the table that was made.
