# 0267: What a drive may erase without a question

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-27)
- Date: 2026-12-26
- Phase: 12m
- Governs: `libraries/storage/any-drive/`, `libraries/storage/drive/`,
  `libraries/storage/exfat/`, `libraries/storage/fat/`, `libraries/storage/partition/`

## Context

A program takes the card or the stick that a person puts in, and one button makes it
usable: `erase_and_format()`. The worst that can happen is that this person's data is
gone. Decision 0245 item 11 had it look at the first block and at six more, for FAT, exFAT
and NTFS. Behind a blank first block it erased a disk of Linux, of a RAID or of another
partition table without a word. A first block that says "FAT" is no proof either: ext4,
swap space, md's RAID and ZFS leave that block as it was, sometimes for years.

And a format can be cut at any byte. What is left has to be known as the program's own, or
be what was there before. Else a card is lost to the program, or a stranger's disk is taken
for a format that was begun.

## Alternatives

- **Ask a person each time.** A new card is the common case, and a device without a screen
  can ask nobody.
- **Read all of the disk** before a blank one is taken: 7 minutes for 32 GB at 80 MB/s.
- **Look through every disk**, one with a healthy volume too. A card that is used is not
  blank, so the look could only say what is known anyway: the volume's files are there.
- **A list of file systems alone**, as Linux's `blkid` has. It misses what is not in it.
  So a blank disk needs no list here, and the list is only for a disk that has a volume.
- **A number of the format in the mark**, checked with a sum. Two forms more to know, and
  the whole mark, 390 bytes that nothing else writes, is as good.

## Decision

- **1. What is taken**: a blank medium, or a disk or card whose one partition for files is
  FAT, exFAT or NTFS, with everything on it. That a disk of a Windows computer in a USB
  adapter is such a one is said in the first sentence of the guide and of `erase.hpp`. So
  is a Raspberry Pi's card: the start-up partition is the only one of its two for files.
  That one goes, the Linux beside it stays, and the Pi no longer starts. Everything else
  is refused, and in doubt it is refused. The other ways are `erase_partition(shown)`, for
  the partition that a person was shown, and `erase_whole_disk()`, which takes all of it
  whatever is there.
- **2. A first block alone never permits.** A volume counts when it holds together: FAT's
  parts fit the medium and both tables begin with the medium's byte; the checksum of one
  of exFAT's two boot regions is right, and its FAT begins with the two entries that every
  exFAT has (the regions are only the first 12 KiB, and a system that begins behind them
  leaves them whole); the first record of NTFS's $MFT is where the first block says. And
  none of the marks may stand beside it that other systems are known by
  (`foreign_marks.hpp`). That is a list of common systems: those whose mark is four bytes
  or more, or two with a check of the fields around them. Of the RAIDs of
  controllers it has Intel's and SNIA's DDF, not each maker's own, and the systems of the
  nineties are not in it.
- **3. 55AAh with a used entry is a partition table**, also a damaged one, and also behind
  the fields of a volume, which a program that writes a table leaves there. The messages
  of a volume's start program lie in the same bytes, so an entry counts there only when
  its status is one that a table can have, 0 or 80h. For FAT that is all. An exFAT volume
  with such an entry counts when the checksum of its first boot region is right, for that
  covers the entry. NTFS has no such sum: it does not count when the entry begins on the
  disk.
- **4. A partition is taken only when its type is for files.** Linux's RAID in a partition
  of its own type keeps the first block of the volume in it. A GPT without partitions whose
  MBR names one of another type than EEh is refused. So is a table that was written for
  blocks of 512 bytes, in a reader with larger ones.
- **5. Blank means looked at.** The first 16 MiB and the last 2 MiB whole, and 128 KiB at
  each power of two and at 128 places between, at most 39 MiB: any byte but 00h, or but FFh,
  is data. Data that lies only between these places is not seen, and the guide says so. The
  look can be stopped, and tells where it met something.
- **6. The stop is asked for once more directly before the first write**, whatever was
  looked at.
- **7. The mark of a format** is one write into bytes 120 to 509 of block 0, behind all
  that a volume has there and over the four entries of a table. Only the whole mark says
  that a format was begun. A part of it says nothing: the disk is judged as if it were not
  there, and what a volume is known by is untouched. The mark permits unless a mark of
  another system stands beside it.
- **8. After the mark the format ends what was there**: the second first block of exFAT and
  of NTFS, and each mark of another system. Then it writes the new volume with the mark
  still in block 0. The last write of all takes the mark away and adds the 55AAh.
- **9. An `erase_whole_disk()` that was cut early has to be said again**, when the cut left
  a part of the old table or a mark of another system. The person who said it is there; to
  guess would let any damaged table be erased.
- **10. `erase_partition(shown)` looks again**: at the table, at the medium's number, at the
  partition's first block and at what it holds. What differs is `not_as_shown`. It writes
  nothing outside the partition. A first block that cannot be read is shown as that, and
  can be erased.
- **11. A block that cannot be read stops `erase_and_format()`, and not
  `erase_whole_disk()`.** On a device that counts its media the second looks whether the
  medium is still the same, and formats once more without a read.
- **12. A card detect that is tied to ground is a wrong wiring, and costs one call.** Such a
  slot says "a card is there" for ever. The first call that needs the next card fails: it
  throws `was_away` when it changes files, else the device's failure. Nothing is written to
  the next card, and the call after it takes that card. Until then what lies in memory
  answers for the old card. To ask the card for one block at each call would tell sooner.
  It would cost every program with a right wire that, and a pin that is not connected can
  be left out of the configuration, after which the drive looks for a card by itself.

## Consequences

- A blank card of any size takes up to 39 MiB of reading before its first format: half a
  second at 80 MB/s, 15 s over a slow SPI. A card with a volume takes 40 to 60 reads.
- A card whose FAT is damaged at its beginning, or whose exFAT has both boot regions
  damaged, is refused. The program says so, and a person says `erase_whole_disk()`.
- An exFAT volume whose second boot region is damaged, and whose format is cut within the
  very first write, asks again.
- Not seen: data only between the places of item 5; a system that is not in the list and
  stands behind a volume that is still whole, or that was written after a whole mark
  without touching block 0.
- `open()` does not look for other systems' marks. A FAT volume that holds together is
  mounted, and a program's file goes into clusters that it says are free.
- A program that never erases has 864 bytes of code more, of 190 KB: it tells a first copy
  of a table that cannot be read from one that is damaged.
- Within the format itself only the device can tell that a card was exchanged. `sd::card`
  and `usb::stick` do.

## Evidence

- `partition_format_test`: each byte at which the first two writes can be torn, over eleven
  first blocks and for both block sizes. `drive_erase_test`: some 6,000 cuts of whole
  formats, each formatted again or not begun; behind a table or something unknown 6 % of
  them ask again. A second reader's sweep of 8,960 cuts over real FAT and exFAT volumes
  found none that lost half of the old one. `drive_theirs_test`: the marks of ten other
  systems behind whole volumes of three kinds and behind a mark, against the calls that
  erase.
- By hand on 2026-12-26, with image files from `mke2fs` 1.47, `mkswap`, `mkfs.minix`,
  `mkfs.bfs`, `mkfs.cramfs`, `mkfs.vfat` and `sfdisk` (util-linux 2.39.3): each of the other
  systems was refused, also behind a kept FAT first block, and each FAT disk was taken.
- Not shown: a real card or stick, and disks of the other tools in the list, which are not
  on this machine: their places are from their documents.
