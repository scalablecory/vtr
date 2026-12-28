# Changelog: kept

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0

- New: `kept::value<T>(medium, where)` with `load`, `load_or`, `load_as`, `save` and
  `claim`, on every `io::block_device` and `flash::device` (decision 0245). Hazards, by
  the README's titles: "The very first save is not protected", "One damaged copy is no
  failure", "A cached read can hide a disk that is gone", "Two places that overlap", "A
  smaller `page` than the chip's", "A slice that does not begin at a multiple of 4096
  bytes", "`page`, `room` and `at` can never change", "Two members that change places are
  not seen", "The medium can lie", "A card may damage sectors beside the one that it was
  writing".
- The bytes on the medium have format 2: on blocks each copy has a mark behind it, in a
  sector of its own, so a place there is 16 KiB and not 8, and begins at a multiple of
  4096 bytes (`not_aligned`). A place of format 1 is `other_version`: `claim()` takes it,
  and its value is lost. With format 1 a cut could lose a finished save on a disk that
  cannot read a torn sector.
- A copy that the medium cannot read no longer stops every call: `load()` gives the other
  one, and the new `may_be_older()` is true when that can be the value before the last.
- `may_be_older()` is also true for a copy in flash whose bytes went bad and can be read:
  the marks behind it are now looked for without its size.
- `.page` smaller than what the flash device says of itself is refused (`small_page`).
- New hazard, tried on a simulated disk: "A disk that says yes to a flush and does
  nothing".
- A usage guide, `USAGE.md`: a thermostat's settings through a power cut, a score in a
  disk image, and the program's next version.
