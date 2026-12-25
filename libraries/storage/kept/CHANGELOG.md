# Changelog: kept

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0

- New: `kept::value<T>(medium, where)` with `load`, `load_or`, `load_as`, `save` and
  `claim`, on every `io::block_device` and `flash::device` (decision 0245). Format 1 of
  the bytes on the medium. Hazards, by the README's titles: "The very first save is not
  protected", "One damaged copy says nothing", "Two places that overlap", "A smaller
  `page` than the chip's", "`page`, `room` and `at` can never change", "Two members that
  change places are not seen", "The medium can lie", "A card may damage sectors beside the
  one that it was writing".
- A usage guide, `USAGE.md`: a thermostat's settings through a power cut, a score in a
  disk image, and the program's next version.
