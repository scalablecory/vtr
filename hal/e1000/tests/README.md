# e1000 tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec hal/e1000/tests/mutations.json`).

## e1000_test

`tests/e1000_test.cpp`, every case on both chips against register models
(`vtr/e1000/testing/sim_nic.hpp`, written from the 82574 and 82576 datasheets: register
access semantics with a recorded fault for an undeclared offset, a wrong width or the
wrong direction, CTRL.RST, GIO master disable, MDIC to the PHY, the MSI-X interrupt causes
and masks with EIAC as QEMU models them, the descriptor rings with DMA checked against the
driver's mappings, and rule checks: ring registers changed while enabled, RDLEN not a
multiple of 128, a tail past the ring, a malformed transmit descriptor). Cases:

- the init register sequence; polled mode;
- init failures (a reset that never clears, no valid MAC, bad ring sizes and vectors, an
  empty pool, unmappable or misaligned ring memory, bus mastering that never stops, a PHY
  that never answers or errs, a queue that never enables);
- the shared packet contract (`io/testing/packet_contract.hpp`), case by case;
- rings of 8 wrapping in both directions; a full receive ring;
- receive errors, frames over several descriptors and bad lengths dropped with their
  buffers reposted; done bits on descriptors the device does not hold ignored;
- a full transmit ring; DMA refusals on both paths; small caller leases;
- receive interrupts re-armed and none for transmit; link changes on their own vector,
  each acknowledged;
- shutdown with buffers in flight and a waiting receive; a reset that sticks at shutdown
  panics; a removal seen by `link_changed()`, or first by `shutdown()`, before its reset
  and during it;
- frames of 1 to 17 bytes, and one that its buffer has no room to fill; a frame sent
  without a link, which leaves when there is one;
- the PCI probe (BARs, MSI-X table, refusals; a second probe, taken or refused, of one
  object).

## e1000_card_test

`tests/e1000_card_test.cpp`: `card` over `vtr/e1000/testing/sim_pc.hpp`, the same models
in the slots of a simulated PC, in simulated time. Each case checks at its end that the
card gave its pages, buffers and mappings back, that it got the bus only after its reset,
and that it had lost the bus before its memory was given back. 14 cases on each chip:

- found, started, sends and receives; nobody there;
- how many frames it has places for, all of which it takes, and how many it still has;
- a card with MSI alone, or without interrupts: refused with one, and polled without;
- a start that fails at each step, and the next one, which works;
- a line that never fires (a frame is a second late at most) and one that two cards share;
- pulled out while a receive waits, and while it sends; back in its slot, and another
  card, which does not get the last one's address; reset by something else while a
  receive waits;
- a canceled receive, a shutdown, and one that the card does not follow; the cable, by
  `io::link_change`.

And two: each error's words, code and kind, and the time that a broken card holds the core.

## e1000_writeback_fuzz

Drives a hostile device (forged write-backs, stray done bits, split frames, a stalled
ring, refused mappings, link flaps) and checks that every buffer and mapping comes back.
A 300 s campaign ran 529,876 inputs over 1249 edges, clean.

## QEMU and the simulated twins

- `m1_uefi_e1000e` and `m1_uefi_igb` (preset `kvm-x86_64`): the web application gets its
  address by DHCP, answers mDNS, HTTP and ping, and reports a link flap through the QEMU
  monitor, confirming its lease after.
- `m1_sim_e1000e` and `m1_sim_igb` (and their `_stats` forms) run the web application's
  link fault matrix on each chip over the same models.
