# Changelog: e1000

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Added: `has_room(frames)` of both drivers and of `card` (`io::bounded_packet_device`):
  whether the next sends find a place in the ring, asked before a packet is made. It looks
  at what was sent since.
Usage guide unchanged: the network asks, and a program does not.
- `card::tx_places()` and `tx_in_flight()`: how many frames it has places for, and how
  many are taken, for a machine whose cores share the card (`net::many_core_board`).
Usage guide unchanged: the network asks, and a program does not.
- `vtr/e1000/card.hpp` (decision 0246): `card`, with `e1000e_card` and `igb_card`, an Intel
  card that starts in one call over a `pci::host`, throws in words, sleeps until the card
  interrupts, and notices when it is gone. `vtr/e1000/testing/sim_pc.hpp` is a simulated
  PC for programs over it. The usage guide shows both.
- `nic_device` lets the card reach memory only after its reset, where its waits have
  `begin_dma` (`card`'s): one that did not stop earlier cannot write into memory that is
  no longer its own.
- `describe(init_error)`: why the card does not start, in words for the person who runs the
  program. `nic_config::valid()`: whether both rings have a possible size.
- The register models are public, for a program's own tests:
  `vtr/e1000/testing/sim_nic.hpp`.
- [A usage guide](USAGE.md), with an example for each task that a test runs, and one that
  boots on both chips (`guides_e1000_qemu`).
- Fixed: `shutdown()` of a card that was pulled, and that no `link_changed()` had noticed,
  panicked after waiting for its reset. It is counted in `removals`, the buffers come back,
  and later operations are `io_failure`.
- Fixed: a frame shorter than 17 bytes, which both chips refuse, went to the chip as it
  was. It is filled with zeros, and is `invalid_argument` when its buffer has no room.
- Fixed: `link_up()` stayed true after `shutdown()`.
- The hazard "No settle time after reset" is "Real cards need more than QEMU's", with what
  Linux does for these chips and this driver does not.
- Fixed: `pci_function::probe` of a second function without a usable MSI-X table kept the
  first one's, and `set_msix` then wrote to the wrong device; a refused probe kept the
  first one's registers. Breaking: `probe` is `[[nodiscard]]`.
- 13j E8 Packet devices (decision 0096): `nic_device` throws its failures
  (`io::packet_failures`): after `shutdown()` `state_conflict` (`closed`), a refused frame
  `invalid_argument` (was `message_too_long`); a removed device (STATUS all ones at
  `link_changed()`, counted in `removals`) stops the driver with `io_failure` until the
  next init, and `shutdown()` does not reset it. `max_frame` is gone: a sent frame fits
  `io::frame_fits`, so an 802.1Q-tagged frame of the MTU (1518 bytes) is sent. The model
  gains `options::removed`; the packet contract's converted cases run on both chips.
- DMA ordering through `hal/barrier` (decision 0095): the C++ fences (`dmb ish*` on
  AArch64) become outer-shareable `dma_wmb`/`dma_rmb`; the zeroed rings before their
  registers, a transmitted buffer's DD before it is handed on, and the write-backs read
  before the receive refill are now ordered. The model checks a `dma_wmb` before each
  tail that moves.

## 0.1.0

- 13b review fixes (P13B-13): the ring memory's static mapping is the span later
  unmapped, and is ended when its address is refused; a second receive while one waits
  fails with `no_buffer_space` instead of replacing the first.
- First version (phase 13b, decision 0060): the Intel 82574L (QEMU `e1000e`, legacy
  descriptors) and 82576 (QEMU `igb`, advanced descriptors) as one driver with a chip
  each: one receive and one transmit ring, MSI-X for receive and link changes, the PCI
  probe; the x86-64 UEFI web application on each (`m1_uefi_e1000e`, `m1_uefi_igb`).
