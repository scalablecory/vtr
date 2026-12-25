# Phase 15d: Raspberry Pi 3B bring-up (M13)

Hardware bring-up on the Raspberry Pi 3B, by phase 15's method (its introduction: the
bring-up image turns the subsystems on in order, the contract suites run on the board as
the third backend, each README's "To verify on hardware" list is walked, and what the
board shows is fixed in the model first, then the driver). It writes no new drivers or
features: the code is 13b's, 13f's and 13k's (M8). It needs the owner's board. Split
from phase 15 on 2026-12-17, one phase per hardware target; the items moved word for
word, phase 15's every-board items became one item each per target, and its lists that
named several boards were split by board, each line kept.

The Raspberry Pi boards go by dependency depth: 3B (M13), then Zero 2 W (M14), 4B (M15)
and 5 (M16). The 3B is the first Arm board, so the checks any Arm board can answer are
here.

## Items

- [ ] The bring-up image on the 3B, to its last step. The results go in
      `design/hardware/`, with each difference from the emulated machine explained. Each
      run is recorded with `tools/boards.py record`.
- [ ] The compositions and contract suites on the 3B, and the DMA, cache-coherency,
      interrupt and reset tests (13k item 3) run on it.
- [ ] Cycle and latency costs on the 3B, with 13k item 4's harness (phase 15's list).
- [ ] Entry from the real firmware on the 3B (13k item 9): the exception level actually
      handed over.
- [ ] Verify what emulation could not show (moved from 13b on 2026-12-13), on the 3B:
      - PL011 DMA (13f's item 5, from 13k);
      - P13BS-7: whether the LAN9514 sends its RX zero-length packet (decision 0081);
      - the BCM2837's raw OTP registers, with 13k item 23's probe;
      - DWC2, SD and LAN95xx on a board, with an independent check of the LAN95xx model;
      - the Pi 3B and Zero 2 W compositions' link flap and recovery after a USB loss
        (P13BU-11), which so far ran only in the twins;
      - the 3B's LAN9514 build booted;
      - I²C with SDA held low, and with SCL held low: that GPLEV shows the level of a pin
        that is routed to the BSC, that both lines are high at most one clock after DONE,
        and that the driver answers `bus_stuck` (decision 0243, item 15;
        `libraries/platform/i2c/examples/i2c_pi.cpp` with `on_qemu` false);
      - the coherent-memory test (`kernel_coherence_*_qemu`) under weak ordering, which
        TCG does not show.
- [ ] The 13b review's findings only a board can show, on the 3B
      (`plan/reviews/2026-12-11-p13b-devices.md`; fixed per the manuals already):
      - P13B-5: the BCM2836 doorbell's clear ordered by a DSB (two cores ringing each
        other, no lost wakeup in a soak);
      - P13B-8: whether the BCM2835 shortcut interrupts also set basic-pending bits 8/9
        (Pi 3);
      - P13B-3: memory reservations from the boards' firmware (the Pi's framebuffer and
        CMA).
- [ ] The NEON head scans (`http`) and checksum (`ip`) on an Arm board: their agreement
      tests and benchmarks, which so far ran only under qemu-user (M3 review M3N-12).
- [ ] SD on real cards. (Split from phase 15's "SPI NOR flash on a real part (13f's
      driver), and SD on real cards"; SPI NOR is 15b's.)
  - [ ] The card's controller needs its clock's rate from the firmware. In the trees that
        a Pi boots with, it is behind the clock manager, whose rates no tree says:
        `clock_rate` answers nothing there, and `start_sd` in `examples/web-app/rpi.cpp`
        serves without the card and says why. The mailbox knows
        (`bcm2835::clock_id::emmc`). For the mini UART
        `platforms/aarch64-kernel/src/board.cpp` takes 250 MHz where the tree says
        nothing: right for a Pi 3 at its default, wrong for a Pi 4 (500 MHz).
- [ ] Wi-Fi and Bluetooth on the 3B: 13k items 19 and 20, on its chip revision.
- [ ] Multimedia on the 3B (optional, last): 13k item 21's drivers.
- From phase 15, Raspberry Pi:
  - [ ] **3B:** `rpi-3b` with the LAN9514 hub and Ethernet, in place of QEMU's CDC-ECM;
        the BCM peripherals checked against their models.
- [ ] AArch64 saves all 32 vector registers on each interrupt (WR-H7, S; from the
      whole-repository review, placed by the lead 2026-12-23): 816 bytes a frame
      (`hal/aarch64/src/vectors.cpp`). QEMU does not show the time; measure the entry on
      the 3B, the first Arm board, and save the vector registers only where a handler
      can use them if the cost shows.

## The owner's part

Items that need the owner, moved here from phase 15's "The owner's items" on
2026-12-17. As with the hardware, only the part that needs the owner moved.

- From phase 15, The owner's items:
  - [ ] Wi-Fi peer (13k item 19): the owner loads `mac80211_hwsim radios=0` once (root),
        and to keep it, a modules-load.d entry with `options mac80211_hwsim radios=0`.
        Then the hostapd peer test, which skips until then, runs and passes.
