# Phase 13b: Boards on emulation (M5, with phase 13f)

The boot path, the devices the board compositions use, the compositions and their
reviews, all on QEMU or register models. The drivers no composition needs are
[phase 13f](phase-13f-peripheral-drivers.md), which completes M5; the virtual-machine
items are [phase 13g](phase-13g-virtual-machines.md), which is not part of M5.

Every item of this phase is ticked. The body (its inputs, its testing policy, each item
with its evidence, and the three reviews' fixes) moved to
[done/phase-13b-emulated-devices.md](done/phase-13b-emulated-devices.md) on 2026-12-13.
The phase closes only after the last line (`tools/ci.sh status last-line`) and the M5
review.

The unticked sub-items in the body are the gaps of ticked items. Most name the phase
file that carries them (13f's "Carried from 13b" and "Moved at 13b's close", phase 15's
"Moved from 13b" and its 13b review item). These are carried by no
other phase file:

- [ ] The coherent-memory test under weak ordering, which TCG does not show: on an Arm
      host (phase 14) or a board (phase 15). From the "Entry" item.
- [ ] Cadence GEM: non-coherent DMA and the transmit clock's rate, hazards in
      `hal/cadence/README.md` for the boards (ZynqMP, the Pi 5's GEM).
- [ ] Intel `e1000e`/`igb`: the reset settle delays and the 82576's EEPROM auto-read
      waited for (QEMU models neither).
- [ ] P13BG-12: a test of the PHY poll backoff's use in `kernel.cpp` (QEMU's MDIO does
      not stick).
- [ ] P13BU-13: each hub request its own buffer (today one made while another is in
      flight is refused, and the composition retries).
- [ ] P13BS-10: the HID keyboard's model checks the data toggle after a halt is
      cleared.
- [ ] P13BS-13: the Pi twins' remaining differences from the image
      (`examples/web-app/sim/board_rpi.hpp`'s header): the controller serviced every
      pass, DMA without cache maintenance or a dma-ranges window, the power domain, tree
      and frame-allocator counters not modelled; the SD twin without the GPIO routing or
      interrupt binding.
- [ ] Benchmark numbers for `sd`, `sdhci` and `lan95xx` on a quiet machine.

Decisions to close: first physical NICs (from the list in `decisions-and-risks.md`).

Exit criteria: the body's compositions run in CI on QEMU, each with its simulated twin
and footprint gate, and every driver they use passes its contract suite against QEMU or
its model. Gaps of its items that no composition needs are carried into
phase 13f at this phase's close. M5 is declared when this phase and
[phase 13f](phase-13f-peripheral-drivers.md) are both done: every driver in the two
passes its contract suite against QEMU or its model, and phase 15's remaining items are
only those that need a board.
