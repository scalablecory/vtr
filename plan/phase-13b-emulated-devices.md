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

The unticked sub-items in the body are the gaps of ticked items, each carried by
another phase: 13f's "Carried from 13b" and "Moved at 13b's close", phase 15's "Moved
from 13b" and its 13b review item. The eight the body marks "listed in the stub" were
placed on 2026-12-13 (the lead, under the owner's delegation): to phase 15's "Moved
from 13b", the coherent-memory test under weak ordering, GEM non-coherent DMA and the
transmit clock's rate, and the e1000e/igb reset settle delays and 82576 EEPROM
auto-read; to 13f's "Moved at 13b's close", P13BG-12, P13BU-13, P13BS-10, P13BS-13 and
the sd, sdhci and lan95xx benchmark numbers. This phase has no open item but its close
conditions.

Decisions to close: first physical NICs (from the list in `decisions-and-risks.md`).

Exit criteria: the body's compositions run in CI on QEMU, each with its simulated twin
and footprint gate, and every driver they use passes its contract suite against QEMU or
its model. Gaps of its items that no composition needs are carried into
phase 13f at this phase's close. M5 is declared when this phase and
[phase 13f](phase-13f-peripheral-drivers.md) are both done: every driver in the two
passes its contract suite against QEMU or its model, and phase 15's remaining items are
only those that need a board.
