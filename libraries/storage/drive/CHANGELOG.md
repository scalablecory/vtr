# Changelog: drive

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0

- New (decision 0262): `list`, `read`, `make_directory`, `remove` and `free_bytes`; dates
  of files from a clock, `basic_drive(device, clock, options)`; `changed(stop)`, which
  waits until a card is put in, over a device with `medium_sign()` and `timers()`.
- Changed: a call waits for the one before it, and `turn(stop)` does so with a stop; a
  second call panicked before. `forget()` during a call still panics.
- Changed: a device needs `find_medium()` or `medium_stays`, or a drive does not compile.
- Changed: a file is found in capitals or small letters of any alphabet. The smaller
  `fat::drive<D, fat::ascii_letters>` knows A to Z.
- Its frames are smaller: a look-up took 7.3 KB (exFAT: 12.4) and more with Clang, and
  takes 5.1 KB at most. Hazards named: "A card that is exchanged on an open drive, without
  `changed()`", "A line between a `load()` and a `keep()`".
- New: `basic_drive`, a medium with its volume in one object, used as `fat::drive`
  (`vtr/fat/drive.hpp`; decision 0245) and `exfat::drive` (`vtr/exfat/drive.hpp`):
  `append`, `keep`, `load` and `holds`, which find, mount and repair by themselves;
  `open`, `close`, `forget`; `repair` and `erase_and_format` for a person who said so;
  `volume()` for the rest. Hazards, by the README's titles: "A second program with a file
  of the same name", "A first use that is broken off can ask for `repair()`",
  "`erase_and_format()` on a damaged table", "A cut can cost lines that were safe", "A cut
  can put bytes behind the last safe line that are not the file's", "A card that cannot
  read a sector after a cut", "After a cut a PC may show only `<name>.1A2B3C4D.new`",
  "Somebody who empties the file on a PC", "`open({.read_only = true})` and then a
  change", "A handle of `volume()` can end during a call", "A device that shut down with a
  request in flight".
- A usage guide, `USAGE.md`, for a program that meets cards with FAT and with exFAT.
