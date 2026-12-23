# Changelog: sifive

Versions follow [decision
0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0

- New: the SPI controller of the FU540-C000 as decision 0088's `spi::controller`, polled,
  and its register model. Hazards: the README's "Nothing wakes a sleeping core", "Say
  whether the block has a flash interface" and "A timed-out transaction delays the next
  one".
