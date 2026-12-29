# Phase 15e: Raspberry Pi Zero 2 W bring-up

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Hardware bring-up on the Raspberry Pi Zero 2 W, by phase 15's method (its introduction:
the bring-up image turns the subsystems on in order, the contract suites run on the
board as the third backend, each README's "To verify on hardware" list is walked, and
what the board shows is fixed in the model first, then the driver). It writes no new
drivers or features: the code is 13b's, 13f's and 13k's (M8). It needs the owner's
board. Split from phase 15 on 2026-12-17, one phase per hardware target; the items moved
word for word, phase 15's every-board items became one item each per target, and its
lists that named several boards were split by board, each line kept. It follows the 3B
(15d), whose SoC family it shares.

## Items

- [ ] The bring-up image on the Zero 2 W, to its last step. The results go in
      `design/hardware/`, with each difference from the emulated machine explained. Each
      run is recorded with `tools/boards.py record`.
- [ ] The compositions and contract suites on the Zero 2 W, and the DMA,
      cache-coherency, interrupt and reset tests (13k item 3) run on it.
- [ ] Cycle and latency costs on the Zero 2 W, with 13k item 4's harness (phase 15's
      list).
- [ ] Entry from the real firmware on the Zero 2 W (13k item 9): the exception level
      actually handed over.
- [ ] Verify what emulation could not show (moved from 13b on 2026-12-13), on the Zero
      2 W:
      - the Pi 3B and Zero 2 W compositions' link flap and recovery after a USB loss
        (P13BU-11), which so far ran only in the twins.
- [ ] Wi-Fi and Bluetooth on the Zero 2 W: 13k items 19 and 20, on its chip revision.
- [ ] Multimedia on the Zero 2 W (optional, last): 13k item 21's drivers.
- From phase 15, Raspberry Pi:
  - [ ] **Zero 2 W:** `rpi-zero-2w` with USB Ethernet on the OTG port.
