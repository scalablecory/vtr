# Changelog: partition

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New (decision 0272): `disk.hpp`, for a program that wants a partition of its own:
  `make_table`, `open`, `repair`, `read_table(disk)` and `erase_whole_disk`, on any disk,
  without memory to lend, and with every failure thrown. `table::find(name)`,
  `partition_info::on(disk)`, `name_text()` and `type_name()`, and
  `type_guid::program_data`. `make_table(disk, parts, chance, prepare)` writes what each
  partition has to hold before the table shows it. Hazards named: "A phone may offer to
  erase the card", "Most cards that are sold are not blank", "`make_table` takes a disk
  that a cut format left", "What was on the disk before can still be read", "A partition
  stays open when the card is exchanged", "An old second copy can come back", "An erase
  that was cut off may have done nothing", "A disk that a cut format left, with a bad
  block at the mark of another system", "A drive may refuse one block of a bad sector".
- Fixed: `look()` and what is built on it say `error::io`, nothing is known, of a disk that
  has another size at the end than at the beginning, and `is_whole_volume()` judges block 0
  as it was read by `volume_in()` again.
- Fixed: `is_whole_volume()`, asked for a FAT volume on a disk whose first block names a
  size of sectors that no volume has, as after an exchange of the card, divided by zero or
  read a byte behind the block. It is false now.
- New: `look.hpp`, one reader for `is_whole_volume()`, `find_foreign_mark()` and
  `find_data()`, which are smaller for it and answer as before. `look()` takes any
  `search`: `search_for_volume`, `search_for_mark`, `search_for_data` or a program's own.
  Usage guide unchanged: a program goes on with the three calls.
- Changed: `partition_cost` and its usage guide give the frame bytes with `VTR_ASYNC_FRAMES`
  (on in Linux's presets, `cmake/vtr.cmake`): each frame's header is 16 bytes larger.
- New (decision 0267), for a program that is about to write over a disk:
  `find_data.hpp`, whether one is blank; `whole_volume.hpp`, whether the volume that block
  0 names is there; `foreign_marks.hpp`, the marks of other systems; `begin_format.hpp`,
  the first writes of a format, which can be cut at any byte. Hazards named: "`find_data`
  can call a disk blank that is not", "No foreign mark is no proof".
- Changed: `table::primary` and `table::backup` say what is with each copy of a GPT
  (`copy_state`: absent, sound, damaged, unreadable, foreign), in place of `primary_ok`
  and `backup_ok`.
- Changed: `build_mbr` refuses, as `build_gpt` does, what the reader would refuse or not
  see, and takes the size of the disk.
- Changed: `first_block_says()` calls a block with 55AAh and a used entry a table, also a
  damaged one, unless it names exFAT or NTFS: `is_whole_volume()` looks at such an entry.
- Of the partitions past `MaxPartitions` each is compared with the kept ones, and not with
  one another. That is written down now.
- New: `volume_in(block)`, which of FAT, exFAT and NTFS a volume's first block says it is;
  `first_block_says(block, blocks)`, what the first block of a disk was, also without the
  mark at its end.
- `read_table` takes 5.1 KB of coroutine frames with an optimizing Clang, where it took
  7.9; a whole read of an MBR 6.2 KB and of a GPT 7.5 KB, where both took 10.3.
- New: `vtr/partition/identify.hpp`, what a disk seems to hold when `read_table` finds no
  table, with a text for each answer. Hazard named: "`identify` believes a boot sector".
- New: `domain_of` and `to_errc`, for a caller that throws an `error`.
- `vtr/partition/crc32.hpp` takes its functions from `vtr/core/crc32.hpp`, under the names
  that they had.
- New: `table::copies_differ`, for two sound GPT copies with other partitions.
- `build_gpt` returns false, with nothing written, for partitions that the reader refuses
  or does not see: outside the usable range, reversed, overlapping, or with a type of zeros.
- Fixed: `build_mbr` over the first block of a FAT or exFAT volume kept that volume's boot
  sector as boot code, so both the table and the volume were found afterwards. Hazard
  named: "A new table over an old disk can leave two owners".
- New: `describe(error)`, a text for each error, for the person who runs the program.
- A usage guide, `USAGE.md`: a list of a disk's partitions, one found by its name, and a
  disk image. Its examples replace `partition_example`. Hazards named: no table found does
  not mean an empty disk; the second copy of a GPT may be lost without a word; the second
  copy may be an old one; a disk whose failed reads throw.
- The bodies of the parsers and of `read_table` move to `detail/partition_impl.hpp`
  (a pure move: `partition.hpp` keeps the declarations and their contracts).
- The tests, fuzzer, example and benchmark run on `block::legacy::memory_device` (13j E8
  Block devices: the block devices throw their failures; the reader keeps the old form
  until 13j's E9, and the legacy adapter gives a borrowed scratch lease back as it went
  in, so the backup header is still read after the primary fails).
- New (decision 0051): GPT (both headers, CRC-32) and MBR (with logical partitions)
  read from any `io::block_device`; table builders for tests and image tools.
- Phase 12 storage review (2026-12-11): an unpartitioned FAT or exFAT volume whose boot
  code fails the MBR checks is `kind::none`, not an error (P12S-4); a logical partition
  covering the next EBR, and a GPT usable range covering a header, are refused (P12S-31).
