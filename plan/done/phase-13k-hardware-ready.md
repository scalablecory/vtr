# Phase 13k: hardware-ready, everything phase 15 needs that needs no hardware

The owner's direction for M6 (2026-12-13): hardware bring-up starts when "the code is as
done as it can possibly be"; then the subsystems are turned on one by one on real
hardware until all are tested. This phase holds the code that phase 15 used to write. It
is part of M8, with 13f, and runs after 13j's rest and 13i, so it is written
exception-first (`plan/milestones.md`, "The milestones after M4"). On 2026-12-17, when
the phases were aligned with the milestones, its x86-64 item (7, NUMA) moved to phase 15
(M10, x86-64 bare metal), and its open quiet-machine benchmark items on hello-web's path
(`tcp_bench`, `sync_bench`, the HTTP round trips) to 12h (M6). Each board's bring-up is
its own phase now (15 to 15h); "phase 15" below means them.

How a part with no emulation and no public register specification is written here:
- Build a register or protocol model from the best references available: device-tree
  bindings, vendor application notes, and other operating systems' drivers, read as
  research references and never copied.
- Write the driver against that model, with the contract suite, a fuzz target for what
  the device sends, and a twin where a composition uses it.
- List every assumption the model makes that only the part can confirm in the
  component's README, under "To verify on hardware".

Phase 15 then walks those lists. Item 1 records this as a decision.

The references, what QEMU 11.1.4 models, and draft "To verify on hardware" lists for
each item are in `research/hardware-ready-13k-pi.md` (items 1 and 8 to 18, 23) and
`research/hardware-ready-13k-wireless.md` (items 19, 20 and 22).

The order:
1. Item 1 alone, then item 8.
2. Two lanes:
   - **Pi 4:** 9, then 10 (A72), 11, 12, 13 and 14.
   - **Pi 5:** 10 (A76), then 15 (its root complex after item 12 lands), 16 (after
     13f's RP1 endpoint layer), 17 and 18.
3. Item 23 anywhere.

The shared STB root complex (items 12 and 15) is the critical path. The riskiest items
are the root complex, then GENET with its PHY, then RP1's PIO.

## Every board

- Items 5 (PL011 DMA) and 6 (precision-time hardware drivers) moved to 13f on
  2026-12-14 (public registers; the boundary in `plan/rules.md`).

## x86-64

- Item 7 (NUMA) moved to phase 15 on 2026-12-17: M10, x86-64 bare metal, takes its
  target's 13k preparation.
