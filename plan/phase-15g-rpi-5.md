# Phase 15g: Raspberry Pi 5 bring-up

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Hardware bring-up on the Raspberry Pi 5, by phase 15's method (its introduction: the
bring-up image turns the subsystems on in order, the contract suites run on the board as
the third backend, each README's "To verify on hardware" list is walked, and what the
board shows is fixed in the model first, then the driver). It writes no new drivers or
features: the code is 13f's and 13k's (M8). It needs the owner's board. Split from phase
15 on 2026-12-17, one phase per hardware target; the items moved word for word, phase
15's every-board items became one item each per target, and its lists that named several
boards were split by board, each line kept.

## Items

- [ ] The bring-up image on the 5, to its last step. The results go in
      `design/hardware/`, with each difference from the emulated machine explained. Each
      run is recorded with `tools/boards.py record`.
- [ ] The compositions and contract suites on the 5, and the DMA, cache-coherency,
      interrupt and reset tests (13k item 3) run on it.
- [ ] Cycle and latency costs on the 5, with 13k item 4's harness (phase 15's list).
- [ ] Entry from the real firmware on the 5 (13k item 9): the exception level actually
      handed over, and the Pi 5's PSCI start.
- [ ] Cortex-A76 cache geometry and errata (13k item 10) confirmed on the part.
- [ ] Verify what emulation could not show (moved from 13b on 2026-12-13), on the 5:
      - P13BG-7: the GEM's outer-shareable barriers for rings and doorbells (TCG does not
        reorder; the Pi 5's GEM);
      - Cadence GEM: non-coherent DMA and the transmit clock's rate (the hazards in
        `hal/cadence/README.md`).
- [ ] The 13b review's findings only a board can show, on the 5
      (`plan/reviews/2026-12-11-p13b-devices.md`; fixed per the manuals already):
      - P13B-7: the image's lines invalidated before the caches go on, after a
        chain-load (Pi 5);
      - P13B-2: PSCI secondaries entered at EL2 under the boards' own TF-A.
- [ ] Wi-Fi and Bluetooth on the 5: 13k items 19 and 20, on its chip revision.
- [ ] Multimedia on the 5 (optional, last): 13k item 21's drivers.
- From phase 15, Raspberry Pi:
  - [ ] **5:** BCM2712, RP1 (13f's drivers and 13k item 16), the PMIC and RTC; then
        `rpi-5` (13k item 18).
