# Phase 15h: ZynqMP (ZCU102) bring-up

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Hardware bring-up on a Xilinx ZynqMP board (QEMU's `xlnx-zcu102`, where 13b's GIC-400 and
Cadence GEM composition runs), by phase 15's method (its introduction). It writes no new
drivers or features. Split from phase 15 on 2026-12-17, one phase per hardware target:
phase 15's lists named the ZynqMP beside the Pi boards, but no milestone of M10 to M17
names it, so by the owner's rule ("work no milestone names belongs to M18", 2026-12-17) it
is M18's until the owner says whether a ZynqMP board is a target at all. The lines moved
word for word from phase 15's lists, split by board.

## Items

- [ ] The bring-up image on a ZynqMP board, to its last step. The results go in
      `design/hardware/`, with each difference from the emulated machine explained. Each
      run is recorded with `tools/boards.py record`.
- [ ] The compositions and contract suites on the board, and the DMA, cache-coherency,
      interrupt and reset tests (13k item 3) run on it.
- [ ] Verify what emulation could not show (moved from 13b on 2026-12-13), on the
      ZynqMP:
      - P13BG-7: the GEM's outer-shareable barriers for rings and doorbells (TCG does not
        reorder; ZynqMP);
      - Cadence GEM: non-coherent DMA and the transmit clock's rate (the hazards in
        `hal/cadence/README.md`).
- [ ] The 13b review's findings only a board can show, on the ZynqMP
      (`plan/reviews/2026-12-11-p13b-devices.md`; fixed per the manuals already):
      - P13B-7: the image's lines invalidated before the caches go on, after a
        chain-load (ZynqMP);
      - P13B-6: whether the Cadence UART's RTRIG is an event or a level (ZynqMP);
      - P13B-2: PSCI secondaries entered at EL2 under the boards' own TF-A;
      - P13B-3: memory reservations from the boards' firmware (the ZynqMP's TF-A and
        OP-TEE carve-outs).
