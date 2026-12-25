# Changelog: drive

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0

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
