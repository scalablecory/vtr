# Changelog: drive

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0

- Fixed: a `remove()` or a `keep()` that had returned could be undone by a later power
  cut, after a flush in it that failed once: the disk had lost the directory's sector and
  went on showing it, so the drive's next try found nothing to do. A table's sector could
  stay lost the same way, on a card that was closed and called clean. This needs a device
  that can tell its media apart. New hazard: "After a call that threw because the disk
  failed".
- Fixed: a card whose first block, or a sector of whose FAT, could not be read after a
  power cut was an I/O failure for ever, though the card has a copy. A volume that writes
  never reads from a copy, and a volume that reads from a copy never writes: a change
  writes the FAT's sector again when the second FAT is what a cut leaves, and everything
  else waits for a person, with a text that names the call (`first_block_lost`,
  `file_table_lost`, `copy_unproven`). Nothing that erases looks at a copy. New hazards:
  "A card that cannot read a sector after a cut" and "An old copy of a first block can
  speak for a volume that is gone".
- Changed: a repair that cannot tell which of two files is right throws the new
  `error::beyond_repair`, whose text names what helps. It threw the volume's `corrupt`:
  "a repair may help". New hazard: "A disk that says yes to a flush and does nothing".
- New: `open_from_copies()`, `repair_from_copies()`, `opened_from_copies()` and
  `reads_copy()`. No call writes a volume's first block from its copy
  (`first_block_lost`): nothing on the disk proves that it is still this person's. Copy
  the files off, then format.
- New: the list of a drive that is open by its copies has `entry::may_be_deleted`, for a
  name behind a lost sector, and `entry::own_name()` with `entry::left_by_keep`, for a
  file that a cut `keep()` left beside its name. New hazard: "A name behind a lost sector
  of a directory may be a deleted file's".
- Fixed: a device that cannot say that its card was exchanged could have an `append()` cut
  the file on the next card to the length that it had on the first. It is cut only when
  what is too much is this call's own; else `was_away`.
- Fixed: a read that failed while the volume was mounted was forgotten, so that the first
  write could go to another card in the same slot. The drive looks at the card again.
- Changed: a `keep()` over FAT takes two flushes more, so that no cut takes both tables.
  Usage guide unchanged: the calls are the same.
- Fixed: on x86, a card that was exchanged for a blank one while `erase_and_format()` or
  `partition_to_erase()` looked at its FAT volume could end the program, by a division by
  zero. Nothing had been written.
- Changed: a call that erases links only the steps that it takes. `erase_whole_disk()` had
  50 KB of code and has 25, `erase_and_format()` 38, `partition_to_erase()` with
  `erase_partition()` had 56 KB and has 44 (without `VTR_ASYNC_FRAMES`). What each does is
  the same.
  Usage guide unchanged: the calls are the same.
- Changed: the README's size table and `benchmarks/counts.json` give the bytes and
  instructions with `VTR_ASYNC_FRAMES` (on in Linux's presets, `cmake/vtr.cmake`): each
  await enters and leaves its frame (load 64 bytes +7.5 to +7.8 %, keep +5.0 to +5.6 %).
- Fixed (decision 0267): `erase_and_format()` erased a disk of Linux, of a RAID or of any
  system that it did not know when the first block was blank, or was left from an old
  volume. A blank medium is looked at now, up to 39 MiB of it. A volume has to hold
  together, with no other system's mark beside it, and its partition has to have a type
  for files. In doubt it is `may_hold_files`. A format that a power cut broke off at any
  byte is known as one, or the medium is as it was. The stop is asked for once more
  directly before the first write. New: `erase_and_format(how, look)`, which can be
  stopped and tells where it met something; `partition_to_erase()` and
  `erase_partition(shown)`, for a program that asks a person first, with
  `error::not_as_shown`; `vtr/drive/erase.hpp`. `erase_whole_disk()` needs no block that
  can be read. Hazards named: "`erase_and_format()` erases a disk of Windows",
  "`erase_and_format()` does not see everything", "An old FAT volume can be mounted on a
  disk that another system uses now".
- Fixed: on a drive held open, a card that was at a PC meanwhile could lose what the PC
  had written. An `append` that was tried again cut its file back to the length before,
  and a call after a `keep()` wrote an old sector of the directory over the PC's. Nothing
  that was read before the card was away is used now: the next call opens the card anew.
  When the card goes away in the middle of a call, after a use of `volume()`, or before a
  `remove()`, a `keep()` or a `read()` that is not at a file's beginning, the call throws
  the new `error::was_away`.
  After a failed request over an `sd::card`, `volume()` writes nothing until a call has
  looked. In a slot without the wire that tells of cards this costs a read of one block
  for each call on an open drive; elsewhere nothing. `keep()` on an open FAT drive takes
  13 flushes, where it took 12. Hazards named: "A card that goes away in the middle of an
  `append()`", "A card detect that is tied to ground", "A card that is exchanged in a
  USB reader".
- Fixed: `erase_and_format()` erased the whole disk with all partitions when none of them
  held this file system, also when a cut in an earlier `erase_and_format()` had left it
  so, and when the table was damaged or had lost its mark. It takes the only partition for
  files then, or refuses. A disk without a table is erased only when its first block is
  blank or a volume's and nothing else speaks for files; else the new
  `error::may_hold_files`. New: `erase_whole_disk()`, for a person who means that. Hazard
  named: "`erase_whole_disk()` asks for nothing".
- Fixed: each card that was pulled out of an open drive cost 8 KB of memory for good
  (exFAT: 16 KB), on an `sd::card` and a USB stick. Memory is given up only when the
  controller shut down.
- Fixed: `list()` leaves out an entry whose name cannot be in a path, and `is_whole()` is
  false. With a `/` in it, `remove("/" + name)` removed another file.
- Fixed: beside a partition that cannot be read, another one was taken, and erased. It is
  taken only when it has the file named by `options::ours`; else `which_partition`.
- Changed: a program whose calls only read (`load`, `read`, `list`, `holds`,
  `free_bytes`) links no code that writes.
  Usage guide unchanged: the calls are the same.
- Changed: `keep()` and `remove()` refuse a file marked read-only, with the volume's
  `read_only`. Cameras protect a picture so.
- Changed: a drive that is destroyed while a call runs or waits, `changed()` included,
  ends the program and says so.
- New (decision 0262): `list`, `read`, `make_directory`, `remove` and `free_bytes`; dates
  of files from a clock, `basic_drive(device, clock, options)`; `changed(stop)`, which
  waits until a card is put in, over a device with `medium_sign()` and `timers()`.
- Changed: a call waits for the one before it, and `turn(stop)` does so with a stop; a
  second call panicked before. `forget()` during a call still panics.
- Changed: a device needs `find_medium()` or `medium_stays`, or a drive does not compile.
- Changed: a file is found in capitals or small letters of any alphabet. The smaller
  `fat::drive<D, fat::ascii_letters>` knows A to Z.
- Its frames are smaller: a look-up took 7.3 KB (exFAT: 12.4) and more with Clang, and
  takes 5.1 KB at most. Hazards named: "A card that is exchanged on an open drive",
  "A line between a `load()` and a `keep()`".
- New: `basic_drive`, a medium with its volume in one object, used as `fat::drive`
  (`vtr/fat/drive.hpp`; decision 0245) and `exfat::drive` (`vtr/exfat/drive.hpp`):
  `append`, `keep`, `load` and `holds`, which find, mount and repair by themselves;
  `open`, `close`, `forget`; `repair` and `erase_and_format` for a person who said so;
  `volume()` for the rest. Hazards, by the README's titles: "A second program with a file
  of the same name", "A first use that is broken off can ask for `repair()`",
  "A cut can cost lines that were safe", "A cut
  can put bytes behind the last safe line that are not the file's", "A card that cannot
  read a sector after a cut", "After a cut a PC may show only `<name>.1A2B3C4D.new`",
  "Somebody who empties the file on a PC", "`open({.read_only = true})` and then a
  change", "A handle of `volume()` can end during a call", "A device that shut down with a
  request in flight".
- A usage guide, `USAGE.md`, for a program that meets cards with FAT and with exFAT.
