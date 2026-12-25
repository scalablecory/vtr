# Phase 15b: RP2350 bring-up (M11)

Hardware bring-up on the RP2350, both core types, by phase 15's method (its
introduction: the bring-up image turns the subsystems on in order, the contract suites
run on the part as the third backend, each README's "To verify on hardware" list is
walked, and what the part shows is fixed in the model first, then the driver). It writes
no new drivers or features: the code is 13f's and 13k's (M8). It needs the owner's
hardware. Split from phase 15 on 2026-12-17, one phase per hardware target; the items
moved word for word, and the every-board items became one item each per target.

## Items

- [ ] The bring-up image on the RP2350, to its last step. The results go in
      `design/hardware/`, with each difference from the emulated machine explained. Each
      run is recorded with `tools/boards.py record`.
- [ ] The compositions and contract suites on the RP2350, and the DMA, cache-coherency,
      interrupt and reset tests (13k item 3) run on it.
- [ ] Cycle and latency costs on the RP2350, with 13k item 4's harness (phase 15's list).
- [ ] SPI NOR flash on a real part (13f's driver). (Split from phase 15's "SPI NOR flash
      on a real part (13f's driver), and SD on real cards"; SD on real cards is 15d's.)
- From phase 15, Microcontrollers:
  - [ ] RP2350: the constrained profile and `hal/rp2350` on the real chip, on both the
        Cortex-M33 cores (decision 0038) and the Hazard3 RISC-V cores (decision 0041).
        Verify the assumptions in `hal/riscv/README.md` (Xh3irq, the SIO's `mtime`).
  - [ ] The faces of the RP2350's buses, pins and timer that decision 0243 adds (its items
        13 and 14), on the part: `rp2350_house_pico2.cpp` (a register read over I²C and a
        button), and a command over SPI.
  - [ ] A Si5340 that loses its power and gets it back: that its sticky SYSINCAL flag is
        up afterwards, which decision 0243's item 11 takes from the reference manual. On
        the GPSDO HAT (phase 13e), or any board with the chip.
- [ ] ChaCha20 runs one block at a time (WR-S8, M; from the whole-repository review,
      placed by the lead 2026-12-23). Phase 12k left it out: it matters on boards without
      AES, and the RP2350 is the first of them. Several blocks in parallel, with the
      RP2350's numbers before and after.
