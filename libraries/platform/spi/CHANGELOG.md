# Changelog: spi

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `vtr/spi/immediate.hpp`: `immediate` makes a controller for tasks out of a driver that
  waits for its bus, such as the RP2350's or `serial-bus`'s simulated one (decision 0243).
  Its device's `rate` changes the clock of a chip that starts slowly.
  Usage guide unchanged: the chips in it run at one clock from the start.
- `vtr/spi/chip.hpp`: `chip_at` gives a chip that takes its buffers from a pool, `command`
  sends a command and reads its answer or sends its data in one line, and `silent` tells an
  answer that no chip sent (decision 0243).
- A new error, `timed_out`, from `io::within`. Breaking for a `switch` over all values.
- The guide's programs are written with these, and with `exec::run`.
- `describe(error)`: what happened and what to look at, for the person who runs the
  program.
- `USAGE.md`, the usage guide, on examples that replace the one that only called the API: a
  knob on a converter, a flash chip that says who it is, with its faults, and the same on a
  Raspberry Pi 3, which QEMU boots. The README has the common sections.

## 0.1.0

- First version (phase 13f, decision 0088): device configuration (mode, bit order, word
  size, duplex, chip-select polarity and timing, clock, fill word), multi-segment
  transactions over one lease, the device and controller concepts, a simulated controller
  with faults, and the contract suite.
- Known hazards: the bytes moved before a fault went out.
