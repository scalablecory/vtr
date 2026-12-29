# Phase 26: The other boards on QEMU and models

Everything that the Raspberry Pi 4B, 5 and Zero 2 W, the RP2350, the ESP32 and large x86-64
machines need and that can be written without them. From phases 13f, 13k and 15. The boards
themselves are phases 15 to 15h.

**Reached when** each part below has a driver that passes its contract suite on QEMU or on a
model, or is named as not supported, with what only the board can answer under "To verify on
hardware"; what is left in phases 15 to 15h then needs a board.

## What holds for every item

The method is [phase 25](phase-25-pi-3b-emulated.md)'s. The order, by worth and not by a
board's day (from 13k, whose item numbers these are): the Pi 4's 9, 10, 11, 12, 13, 14; the
Pi 5's 10, then 15 after item 12, 16 after the RP1 endpoint layer, 17 and 18. The shared
PCIe root complex (12 and 15) is the critical path.

## Items

### RP1 against register models (Pi 5) (from phase 13f)

RP1's peripheral specification is public, so its blocks get models.

- [ ] From 13k's item 16 (**5, RP1:**, moved 2026-12-14; PIO stays in 13k):
      - the GEM behind RP1, with PTP timestamps (item 6): ETH_CFG's TSU registers are in
        the public RP1 datasheet, and the GEM's 1588 registers in UG1085;
      - RP1's two USB controllers, DWC3 v3.30b in host mode. The DWC3 path runs first on
        QEMU `xlnx-zcu102`, whose DWC3 with xHCI sits at 0xfe200000. vtr's zcu102 tree
        gains its USB node for that;

- [x] RP1 endpoint layer, against a simulated RP1 on the simulated PCIe bus... (done: plan/done/phase-13f-peripheral-drivers.md)
      - [ ] RP1's RESETS block: no public register description; blocks reset through
            their own drivers, the chip through the secondary bus reset.
      - [ ] The clock generators' parent tables and frequency counter (not public): a
            block's rate comes from the chip's table, which the composition corrects.
      - [ ] `platform::pci_dma` offering RP1's translating, non-coherent DMA domain, for
            RP1's own DMA and USB to reach host memory; the BCM2712 MIP as the lines is
            13k item 15.
      - [ ] The adversarial review.
- [x] RP1 GPIO, pin mux and pads. (done: plan/done/phase-13f-peripheral-drivers.md)
      - [ ] GPIO banks 1 and 2: "reserved for internal use" (3.1), not driven.
      - [ ] Filtered and debounced interrupts (F_M counts IO_BANK0 ticks: needs the TICKS
            block, 3.8).
      - [ ] The adversarial review.
      - [x] The `level_input` concept (a one-shot wait for a level, its interrupt on only
            while waiting; `vtr/gpio/level.hpp`): RP1's `wait_level`, the simulated bank
            and the BCM2835's GPHEN and GPLEN (`gpio_bank`'s `Levels`), with four cases in
            the GPIO contract suite. Decision 0088's amendment for it is proposed. The
            BCM2835 refuses edges and a level wait on one pin at once (one GPEDS bit for
            both).
      - [x] BCM2835: an edge between the write that clears GPEDS and GPLEV's read is
            reported once. The poll reported it, and so did the next (found while adding
            level waits).
            - [ ] An edge just before `arm`'s detectors are on goes unseen and makes the
                  next one read as `both` (README, "Known hazards").
      - [x] An edge between STATUS's read and IRQRESET is delivered: STATUS is read again
            after IRQRESET, only when it lacked a kind the pin is armed for (one more PCIe
            read an edge on a pin armed for both, none on a pin armed for one). RIO_IN,
            which this item proposed, cannot tell an edge before IRQRESET from one after
            it, and would have reported the second one twice. An even number of edges
            within the window stays unseen (README, "Known hazards").
- [x] RP1 DesignWare SSI (SPI) and DesignWare I²C. (done: plan/done/phase-13f-peripheral-drivers.md)
      - [x] DMA for SSI: landed with the RP1 DMA item (`ssi_dma.hpp`).
      - [ ] DMA for I²C (IC_DMA_CR, IC_DMA_TDLR, IC_DMA_RDLR and the model's handshakes).
      - [ ] `rp2350`'s synchronous `i2c_master` ported onto `designware::i2c_controller`
            (its poll-count bounds stay until then).
      - [x] The two copies of the submission... (done: plan/done/phase-13f-peripheral-drivers.md)
      - [x] CTRLR0's SSTE (bit 24) is named and written 0, and the model has an
            SSTE-at-reset option with a test. The bit was written 0 before too (CTRLR0 is
            written whole for each transfer, never modified), so no transfer was wrong.
            SSTE is on the README's "To verify on hardware" list.
      - [x] `rp1::spi_block` refuses a `native_selects` count above the instance's
            (`invalid_argument` at start, before any access) rather than capping it.
      - [ ] The adversarial review.
- [x] RP1 PWM, I²S, clock outputs, and the ADC with its temperature sensor. (done: plan/done/phase-13f-peripheral-drivers.md)
      - [ ] PWM's other modes (leading edge, phase-correct, PDM, PPM, the serialisers), the
            duty FIFO and its DMA, BIND and COMMON_RANGE, the sigma-delta modulator, PHASE
            offsets between channels.
      - [ ] GPCLK as an input (frequency counting).
      - [ ] The ADC's RROBIN and DMA, and the temperature sensor's calibration.
      - [ ] I²S DMA; the left-justified, right-justified and DSP formats; channels 1 to 3
            (TDM over more data lines); WLEN 12 and 20; SCLKG clock gating.
      - [ ] The adversarial review.
- [x] RP1 DMA controller.... (done: plan/done/phase-13f-peripheral-drivers.md)
      - [ ] I²S DMA: designware's I²S controller uses TFCR as its probe of what has left
            the FIFO, and DMA's handshake reads the same threshold; it needs per-block
            progress from the channel (written-back items while running) and a completion
            rule for DMA writes. The DREQ numbers are in `rp1/dma.hpp`. The design (from the
            self-review): a parallel DMA path with a fixed TFCR watermark while the chain
            runs, progress read from the chain, then a bounded wait at TFCR 0 for the last
            frames; about the size of the SSI DMA part.
      - [ ] Host memory: `platform::pci_dma`'s translating, non-coherent domain (13k item
            15), then `dma_block` over it as well as the SRAM.
      - [ ] One DMA engine concept shared by `bcm2835::dma` and `designware::axi_dmac`
            (the queues are mirrored in shape), with a contract suite: a `dma_engine`
            concept in `libraries/platform` beside `machine::dma_domain`, and a
            `dma_queue<Engine, Clock, Depth>` holding the lease queue, time bound,
            completion and quarantine. Both have the quarantine already (`wedged()`;
            `bcm2835_dma_test`'s "wedged" cases), so what is left is the shared concept,
            queue and suite.
      - [ ] The adversarial review.

### RP2350 (from phase 13f)

- [ ] RP2350 Xh3irq (the Hazard3 cores' external interrupt controller: `meiea`, `meipa`,
      `meifa`, `meinext`, `meicontext` CSRs) in `hal/riscv`, behind a CSR accessor a host
      model implements, as the PLIC's lines are on QEMU (moved from phase 9 by Claude
      under the delegation, 2026-12-10: QEMU does not model it).
- [ ] The RP2350 TRNG against a register model, as the constrained profile's entropy
      source (moved from phase 10's entropy item on 2026-12-13). The constrained
      profiles have no TRNG under QEMU (the AN505 has none; Hazard3 has no Zkr), so
      until this lands their compositions have no hardware entropy source.

### Microcontrollers (from phase 13k)

- [ ] 22. ESP32: a decision record that evaluates Espressif's QEMU fork as a development
      tool (a third-party tool, so it needs one). The fork is GPL-2.0-or-later, based on
      QEMU 9.2.2, not upstream, and unsupported by Espressif. It publishes release
      tarballs with SHA-256 checksums.

      Then the port, starting with the ESP32-C3. It is RV32IMC, covered by decision
      0041's xPack GCC. Clang-20's Xtensa target cannot build for the ESP32 or S3, which
      would need Espressif's toolchain fork. The C3 needs:
      - a constrained profile with no atomics (no A extension), which decision 0041's
        assumption does not cover;
      - SYSTIMER for time, since it has no CLINT;
      - its interrupt matrix, since it has no PLIC.

      The console and the profile run on the emulator. GPIO is tested against a register
      model, because the fork models no GPIO matrix, IOMUX or GPIO beyond the strap
      register (`research/hardware-ready-13k-wireless.md`).

- From phase 10, the M4 review's `abort()` for the other freestanding platforms' TLS
  builds:
  - [ ] `abort()` on those platforms exercised: no TLS build on them yet.

Exit criteria:
- every Raspberry Pi board and ESP32 item above runs on QEMU or against its model, with
  its contract suite;
- every model's uncertain points are listed in its component's README;
- each board's bring-up image runs to its last step on QEMU or in its twin.

Phase 15 has nothing left to write except fixes for what the hardware shows.

- From phase 11, One tls::server instance for TCP and QUIC (decision 0217):
  - [ ] No 32-bit preset instantiates `tls::server` (any provider) or quic's
        `tls_server_session`: `vtr_freestanding_probe` has no tls file. Claude's
        reading: a `tests/freestanding/` probe of the client and server over
        `default_provider`, the server over `with_quic_option`, and the session.
- From phase 12g, the error page's strict pay-for-use (from 12d):
  - [ ] no Cortex-M or RV32 image links the capture: the wrap under their GCC
    toolchains' linkers, and the walk through `__wrap___cxa_throw` on the EHABI, are
    untried (the UEFI images on x86-64 and AArch64 run it in `hello_web_qemu`).
- From phase 13f, Carried from 13b:
  - [ ] DWC2 device (gadget) mode for the Zero 2 W's OTG port, as its own item (Claude,
        2026-12-13). Start with a decision record for a device-side USB stack, a new
        portable component beside `usb`: its endpoints, its descriptors, and a CDC-ECM
        function, so the Zero 2 W can be a network device over USB. It is tested against
        a register model of DWC2's device registers and a simulated host. QEMU's DWC2 is
        host-only. Being doable on a model, it stays in M5 (condition 3).
- From phase 25, Measurements that need no board (from phase 13k):
  - [x] Benchmark numbers on a quiet machine (rp1, adc, designware): `rp1_bench`,
    `adc_bench` and `designware_bench`, same run, in their READMEs.
    - [ ] PWM, I²S and the clock outputs have no benchmark case of their own.
- From phase 25, Raspberry Pi (from phase 13k):
  - [ ] 10. Cortex-A72 and A76: cache geometry and the errata that matter without an OS.
        Geometry and features are read at run time, never assumed, and tested against unit
        models of the ID registers. QEMU's CPUs differ from the SoCs: its A72 reports a
        4-way L1D where the BCM2711 has 2 ways, and advertises AES and SHA, which the
        BCM2711 lacks; its A76 reports no L3, where the BCM2712 has 2 MiB.

        The errata: A72 859971 on r0p3 (only an EL3 entry can apply it), and A76 4193800
        (CVE-2025-10263) once mappings change while several cores run. Arm's TRMs and
        SDENs are read for the record; the research had them only through TF-A and Linux.
        The A76's Armv8.2 features go behind phase 8's feature detection.
  - [ ] 11. **4B, BCM2711:**
        - interrupt wiring on GIC-400;
        - the 40-bit DMA4 channels;
        - EMMC2;
        - clocks and resets;
        - the RNG200 and the thermal sensor;
        - the GPIO pull registers.

        The GPIO pulls and EMMC2 run on the pinned QEMU's `raspi4b` (11.1.4, decision
        0049). The others are tested against register models only, because QEMU lacks
        them:
        - it has no RNG200 and no thermal sensor;
        - it models DMA channels 11 to 14 as legacy channels, not DMA4, wired to no GIC
          line;
        - it deletes the PCIe, RNG200, thermal and GENET nodes from any tree it loads.

        EMMC2's model enforces 32-bit-only access, which QEMU does not.
  - [ ] 12. **4B, PCIe:** the Broadcom STB root complex (link, windows, configuration
        access through `pci`'s `config_access` concept, its MSI controller) against a
        model. It is the critical path, because item 15 reuses it. Its details:
        - configuration access while the link is down is a CPU abort, so the driver checks
          the link first and has an SError policy;
        - inbound DMA reaches only 3 GiB on the BCM2711;
        - MSI has 32 or 8 vectors, by MISC_REVISION.

        Then the VL805 reload: tag 0x00030058 with 0x00100000, sent after the BARs are
        assigned and before the first xHCI access, against the 13f mailbox model. QEMU
        answers unknown tags as if they succeeded, so only the model can show a refusal.
        Then 13f's xHCI driver behind it, with the legacy handoff skipped.
  - [ ] 13. **4B, Ethernet:** GENET v5 and the BCM54213PE PHY's vendor registers, against a
        model built from references (see Method). The packet-device contract suite, and a
        fuzz target. The RGMII delays are inverted between Linux's MAC and PHY drivers, so
        the model makes a wrong delay pair visible. The PHY's vendor registers go in a new
        hal/broadcom component; `libraries/net/phy` stays generic, Clause 22 and 45 only.
  - [ ] 14. **4B composition:** `rpi-4b` (GIC-400, GENET with its PHY, xHCI), with its
        twin and footprint gate. It runs on QEMU `raspi4b` as far as QEMU models the
        board.
  - [ ] 15. **5, BCM2712:** with the device tree as the reference, and the C1 and D0
        steppings' different trees both handled:
        - interrupts;
        - clocks, all through the firmware;
        - resets: brcmstb SW_INIT (ids 42, 43, 44) and rescal;
        - RNG and thermal, reusing item 11's drivers;
        - the SD host, with the AON GPIO and pin control its lines need.

        The STB root complex (item 12's driver) to RP1 and to the external connector, with
        its three MSI schemes (its own, MIP1 with 8 vectors, MIP0 with 64), and NVMe on the
        connector (phase 12's `nvme`), all against models.
  - [ ] 16. **5, RP1:** (the GEM with PTP and the DWC3 USB controllers moved to 13f's RP1
        section on 2026-12-14)
        - PIO as a service of RP1's Cortex-M3 firmware: a 256-byte buffer in shared SRAM
          at 0x4040ff00, a doorbell in SYSCFG, and GET_FEATURE("PIO ") returning the base
          operation number at run time; the state-machine FIFOs through DMA. Tested against
          a model of that protocol.

        These sit on 13f's RP1 endpoint layer.
  - [ ] 17. **5, power:** the RTC through the firmware's GET_RTC_REG and SET_RTC_REG (8
        registers), and the throttled, temperature and voltage tags, against the mailbox
        model. Power-off is PSCI. No tag reads the PMIC's ADCs, and direct DA9091
        programming is not publicly documented, so both stay out.
  - [ ] 18. **5 composition:** `rpi-5` (PCIe to RP1, GEM with its PHY, RP1 GPIO and UART,
        xHCI), with its twin and footprint gate.
  - [ ] 21. **Multimedia (optional, last):**
        - a decision record for each of HVS with HDMI and DSI, CSI with the ISP, and the
          codecs;
        - each driver written against a model where the references allow.

        The color library (`media`) is the first consumer.
- From phase 15, x86-64 bare metal:
  - [ ] 7. NUMA: topology from ACPI SRAT and SLIT, per-node memory, and executors placed by
        node. Tested on QEMU with `-numa` topologies. Tuning on a large server stays in
        phase 15.
- From phase 15b, Items:
  - [ ] ChaCha20 runs one block at a time (WR-S8, M; from the whole-repository review,
        placed by the lead 2026-12-23). Phase 12k left it out: it matters on boards without
        AES, and the RP2350 is the first of them. Several blocks in parallel, with the
        RP2350's numbers before and after.
