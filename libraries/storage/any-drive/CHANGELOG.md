# Changelog: any-drive

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0

- Fixed: a card whose first block cannot be read was the device's failure in every call.
  It is `drive::error::first_block_lost`, whose text names the calls that help. New:
  `open_from_copies()`, `repair_from_copies()` and `reads_copy()`. The first one gives
  `any_opened`, whose `other_may_have_ours` says that a damaged volume of the other kind
  may have the program's file too.
  Usage guide unchanged: what they are for is in `drive`'s.
- New: `erase_and_format(how, look)`, `partition_to_erase()` and `erase_partition(shown)`,
  as `drive` has them, and what `erase_and_format()` takes is decided as there (decision
  0267).
- New: `any_drive`, one object with the calls of a drive (`vtr/drive/drive.hpp`) for a
  card with FAT or with exFAT: each call looks which of the two is there (decision 0262).
  `erase_and_format()` and `erase_whole_disk()` make FAT up to 32 GB and exFAT above, and
  `last_repair()` says in one form what either repair changed. Hazards, by the README's
  titles: "On a disk with both, a new file name moves the program", "A code of a volume is
  of its own file system".
