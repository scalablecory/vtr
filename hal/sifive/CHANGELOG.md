# Changelog: sifive

Versions follow [decision
0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## Unreleased

- A usage guide (`USAGE.md`); its example replaces the one that only read an identity.
- Fixed: `next_due()` is due at once after a queued transfer's cancel, and a canceled wait
  for a chip select's idle time no longer delays another device.

## 0.1.0

- New: the SPI controller of the FU540-C000 as decision 0088's `spi::controller`, polled,
  and its register model. Hazards: the README's "Nothing wakes a sleeping core", "Say
  whether the block has a flash interface" and "A timed-out transaction delays the next
  one".
