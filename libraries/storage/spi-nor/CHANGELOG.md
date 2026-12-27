# Changelog: spi-nor

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0

- Changed: `spi_nor_cost` and its usage guide give the frame bytes with `VTR_ASYNC_FRAMES`
  (on by default on Linux, `cmake/vtr.cmake`): each frame's header is 16 bytes larger.
- Fixed: an `open` between two pieces of another operation sent the rest of it to a wrong
  place, and the operation reported success. It now ends with `state_conflict` (`closed`).
  `sizeof(device)` grows by 8 bytes.
- Status bit 5 alone no longer makes a Winbond W25Q128JV read-only: there it protects
  nothing. New: `protection()`, the protection bits that `open` found set.
- `geometry()` says the part's page, which a power cut during a program can damage.
  Usage guide unchanged: `kept` reads it by itself.
- A usage guide, `USAGE.md`: what chip it is, and a new program written and checked. Its
  examples replace `spi_nor_example`.
- New: serial NOR flash parts over any `spi::device` as a `flash::device` (decision 0218):
  the SFDP reader, the commands, the driver, and a register model of a part for tests.
  Hazards: the README's "Parts that correct errors need 16-byte units", "Success is the
  part's word", "One protection bit makes the whole part read-only", "Four-byte mode stays
  on", "A part that goes away is not noticed by a read", "`clears_write_latch = false`
  removes a check" and "Do not reset a part that may be busy".
