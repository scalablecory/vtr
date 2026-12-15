# Phase 15: Hardware bring-up (M6)

The owner's definition (2026-12-13): "the code is as done as it can possibly be. Now
we're turning subsystems on one by one on real hardware until they're all tested." This
phase writes no new drivers or features. Everything that can be written without
hardware was written and tested in earlier phases (13b, 13f and 13g on QEMU and register
models; 13k for the parts with no emulation). Here each board's bring-up image (13k
item 2) turns its subsystems on in order. Each step does three things:
- runs the contract suites as the third backend, after the model and QEMU;
- walks the "To verify on hardware" list in each component's README;
- fixes what the hardware shows: the model first, then the driver, with a test that
  fails without the fix.

Starts after M5, and does not wait for phase 14's clouds (M7). Items are independent
and are done as hardware becomes available.

## Every board

- [ ] The bring-up image on every board and revision, to its last step. The results go
      in `design/hardware/`, with each difference from the emulated machine explained.
- [ ] The compositions and contract suites on the board, and the DMA, cache-coherency,
      interrupt and reset tests (13k item 3) run on it.
- [ ] Verify what emulation could not show (moved from 13b on 2026-12-13):
      - PL011 DMA (13f's item 5, from 13k);
      - P13BG-7: the GEM's outer-shareable barriers for rings and doorbells (TCG does not
        reorder; ZynqMP and the Pi 5's GEM);
      - P13BS-7: whether the LAN9514 sends its RX zero-length packet (decision 0081);
      - the BCM2837's raw OTP registers, with 13k item 23's probe;
      - DWC2, SD and LAN95xx on a board, with an independent check of the LAN95xx model;
      - the Pi 3B and Zero 2 W compositions' link flap and recovery after a USB loss
        (P13BU-11), which so far ran only in the twins;
      - the 3B's LAN9514 build booted;
      - the coherent-memory test (`kernel_coherence_*_qemu`) under weak ordering, which
        TCG does not show;
      - Cadence GEM: non-coherent DMA and the transmit clock's rate (the hazards in
        `hal/cadence/README.md`);
      - Intel `e1000e`/`igb`: the reset settle delays and the 82576's EEPROM auto-read.
- [ ] The 13b review's findings only a board can show
      (`plan/reviews/2026-12-11-p13b-devices.md`; fixed per the manuals already):
      - P13B-5: the BCM2836 doorbell's clear ordered by a DSB (two cores ringing each
        other, no lost wakeup in a soak);
      - P13B-7: the image's lines invalidated before the caches go on, after a
        chain-load (ZynqMP, Pi 4/5);
      - P13B-6: whether the Cadence UART's RTRIG is an event or a level (ZynqMP);
      - P13B-8: whether the BCM2835 shortcut interrupts also set basic-pending bits 8/9
        (Pi 3);
      - P13B-2: PSCI secondaries entered at EL2 under the boards' own TF-A;
      - P13B-3: memory reservations from the boards' firmware (the Pi's framebuffer and
        CMA, the ZynqMP's TF-A and OP-TEE carve-outs).
- [ ] The NEON head scans (`http`) and checksum (`ip`) on an Arm board: their agreement
      tests and benchmarks, which so far ran only under qemu-user (M3 review M3N-12).
- [ ] Cycle and latency costs per board, with 13k item 4's harness:
      - interrupt entry and exit cycles;
      - GPIO write latency, and UART, SPI and I²C transaction latency;
      - the DMA setup crossover;
      - Ethernet packets per second and cycles per packet;
      - cache-maintenance cost and PCIe MMIO latency.

      Measured with the PMU and, where needed, a logic analyzer.

## Hyper-V and x86-64

- [ ] Hyper-V, on the owner's Windows machine: the `hyperv-x86_64` composition (13g)
      on a Generation 2 VM, verifying the enlightenments, VMBus, NetVSC, StorVSC and the
      out-of-band channel. Correct the simulated host where it was wrong. The KVM
      counterpart already runs in CI.
- [ ] x86-64 bare metal on a real Intel NIC (13b's `e1000e` or `igb` driver, or a close
      relative).
- [ ] The phase 6c platform checks on a real machine: own stack and guard page, IST
      stacks and page permissions, and every memory region of a real firmware map.
- [ ] NUMA tuning on a large server (13k item 7's code).

## Microcontrollers

- [ ] RP2350: the constrained profile and `hal/rp2350` on the real chip, on both the
      Cortex-M33 cores (decision 0038) and the Hazard3 RISC-V cores (decision 0041).
      Verify the assumptions in `hal/riscv/README.md` (Xh3irq, the SIO's `mtime`).
- [ ] The GPSDO HAT (phase 13e): order the board (sending the files needs the owner's
      go-ahead), populate it, and bring up its firmware. Answer the datasheet questions
      in its components' READMEs: AS6500, Si534x, the PIO timing, the LC99T's qErr sign
      and pulse, and the salvage OCXO's output and control range. Measure its stability
      against the twin's predictions.
      - From 13e's "For phase 15 (the bench)" (moved 2026-12-14): The datasheet
        questions in each component's README (AS6500, Si534x, the RP2350's PIO
        timing, the LC99T's qErr sign and pulse) stay open until the bench or the
        vendors answer. So do the OCXO's output type and control range on real
        salvage units.
- [ ] ESP32 on a real part (13k item 22's port).
- [ ] SPI NOR flash on a real part (13f's driver), and SD on real cards.

## Raspberry Pi

Board order, by dependency depth: 3B, then Zero 2 W, 4B, and 5.

- [ ] Entry from the real firmware on each board (13k item 9): the exception level
      actually handed over, and the Pi 5's PSCI start.
- [ ] Cortex-A72 and A76 cache geometry and errata (13k item 10) confirmed on the parts.
- [ ] **3B:** `rpi-3b` with the LAN9514 hub and Ethernet, in place of QEMU's CDC-ECM; the
      BCM peripherals checked against their models.
- [ ] **Zero 2 W:** `rpi-zero-2w` with USB Ethernet on the OTG port.
- [ ] **4B:** the BCM2711 blocks, PCIe with VL805 and xHCI, and GENET with its PHY
      (13k items 11 to 13); then `rpi-4b` (13k item 14).
- [ ] **5:** BCM2712, RP1 (13f's drivers and 13k item 16), the PMIC and RTC; then
      `rpi-5` (13k item 18).
- [ ] **Wi-Fi and Bluetooth (all four):** 13k items 19 and 20, on each board's chip
      revision.
- [ ] **Multimedia (optional, last):** 13k item 21's drivers.

## The owner's items

Items that need the owner, moved here from M5 at the owner's direction (2026-12-13). As
with the hardware, only the part that needs the owner moved: the software around each
was done in its phase.

- [ ] Approvals (from 13h's "Approvals"):
      - [ ] A4: settle the `proposed` decision records: accept them in bulk, or name the
            ones in doubt.
      - [ ] E4: delete the merged branches and stale worktrees (deletion needs the
            owner's go-ahead).
      - [ ] C10's part on the owner's machine: memory files outside the repository.
- [ ] Windows (phase 11c): the IOCP, Registered I/O and I/O-ring backends, developed and
      tested under Wine in 11c, run their contract suites in the owner's Windows VM, the
      authority for Windows behaviour. What the VM shows is fixed with a test that fails
      without the fix. The owner's Windows machine also hosts the Hyper-V items above.
- [ ] Listening (phase 13d): the owner's listening and sound choices, each item stopped
      in 13d at a candidate with its measurements ready:
      - comparative listening of the feedforward dynamic band and onset relief against
        static cuts and sustain reduction without onset relief;
      - the control model's strength endpoints, settled on example configurations;
      - the cause of the desired "more analogy" character, and the selected character's
        perceptual thresholds;
      - default changes, made on the artifacts and the owner's preference;
      - the first EQ profile's sound choice;
      - F2 and F4: the owner's listening before the two-control default is frozen.
- [ ] Wi-Fi peer (13k item 19): the owner loads `mac80211_hwsim radios=0` once (root),
      and to keep it, a modules-load.d entry with `options mac80211_hwsim radios=0`.
      Then the hostapd peer test, which skips until then, runs and passes.
- From 13f's "QEMU 11 in CI" (moved 2026-12-14):
  - [ ] The workflows run on GitHub (they need the owner's push).
- From phase 10, "Fit the test tiers" (moved at its close, 2026-12-14):
  - [ ] The GitHub workflows run: not pushed (pushing is the owner's), so neither
        has run.

## Precision time

- [ ] Precision time on real boards (phases 13 and 13k item 6):
      - PPS from a GNSS receiver over GPIO, and NIC timestamps;
      - real oscillators (crystal, TCXO, OCXO) measured and disciplined;
      - NMEA and UBX from a real receiver.
