# Phase 15: Physical hardware

The last phase, started when everything else is complete (the owner's direction,
2026-12-09): final bring-up on real machines. Nothing before it depends on hardware.
Everything that emulation can run has already run there (phases 13b and 13f, M5), so this phase
does two things:
- verifies, on the board, what QEMU and the register models stood in for;
- writes the few drivers whose hardware has no emulation and no public register
  specification.

Each item also verifies the hardware assumptions that earlier phases recorded. Items are
independent and done as hardware becomes available.

This phase is M6, hardware bring-up (the owner, 2026-12-13). It starts after M5b and does
not wait for phase 14's clouds (M7). Hyper-V is here, moved from phase 14.

- [ ] Hyper-V, on the owner's Windows machine: the `hyperv-x86_64` composition, built
      and tested in phase 13g, runs on a Generation 2 VM. On the real host, verify:
      - the enlightenments, VMBus, NetVSC and StorVSC that 13g tested against QEMU and
        its simulated host;
      - the out-of-band channel.

      Fix what differs, and correct the simulated host where it was wrong. The KVM
      counterpart already runs: the x86-64 image boots under `q35,accel=kvm` and reads
      KVM's paravirtual clock.

Decisions to close: device firmware.

## Every board

- [ ] The phase 13b validation image on every board and revision, with the results in
      `design/hardware/` and differences from the emulated machine explained.
- [ ] The phase 13b compositions and contract suites on the board: the third backend,
      after the model and QEMU.
- [ ] Real-hardware DMA, cache-coherency, interrupt and reset tests.
- [ ] Moved from 13b on 2026-12-13 (Claude, under the delegation), each untestable on
      QEMU or a model:
      - PL011 DMA (no QEMU wires a DMA controller to the PL011);
      - P13BG-7: the GEM's outer-shareable barriers for rings and doorbells (TCG does not
        reorder; ZynqMP and the Pi 5's GEM);
      - P13BS-7: whether the LAN9514 sends its RX zero-length packet (decision 0081);
      - the BCM2837's raw OTP registers (moved from 13f on 2026-12-13: no public
        description, QEMU stubs them, the firmware owns them); board detection is done
        through the mailbox;
      - DWC2, SD and LAN95xx on a board, with an independent check of the LAN95xx model;
      - the Pi 3B and Zero 2 W compositions' link flap (QEMU's usb-net models no link
        changes) and recovery after a USB loss (P13BU-11; QEMU's DWC2 model asserts on
        `device_del`): both run in the twins, on a board they run for real;
      - the 3B's LAN9514 build booted (QEMU has no LAN9514);
      - the coherent-memory test (`kernel_coherence_*_qemu`) under weak ordering, which
        TCG does not show (13b's "Entry" item; an Arm host in phase 14 would also do);
      - Cadence GEM: non-coherent DMA and the transmit clock's rate, hazards in
        `hal/cadence/README.md` (ZynqMP, the Pi 5's GEM);
      - Intel `e1000e`/`igb`: the reset settle delays and the 82576's EEPROM auto-read
        waited for (QEMU models neither).
- [ ] The 13b review's findings only a board can show (`plan/reviews/2026-12-11-p13b-devices.md`;
      fixed per the manuals, no QEMU or model test can fail without them):
      - P13B-5: the BCM2836 doorbell's mailbox clear ordered by a DSB before the bits are
        taken (Pi 3, Zero 2 W: two cores ringing each other, no lost wakeup in a soak);
      - P13B-7: the image's lines invalidated before the caches go on, after a chain-load
        from U-Boot or UEFI that leaves lines for the image's addresses (ZynqMP, Pi 4/5);
      - P13B-6: whether the Cadence UART's RTRIG is an event or a level (ZynqMP);
      - P13B-8: whether the BCM2835 shortcut interrupts also set basic-pending bits 8/9
        (Pi 3: the PL011 and USB lines);
      - the PSCI secondaries entered at EL2 (P13B-2) under the boards' own TF-A;
      - memory reservations (P13B-3) from the boards' firmware: the Pi's framebuffer and
        CMA, the ZynqMP's TF-A and OP-TEE carve-outs.
- [ ] The NEON head scans (`http`) and checksum (`ip`) on an Arm host: their agreement
      tests and benchmarks, which so far ran only under qemu-user with the x86 host's
      memory model (M3 review M3N-12; moved from phase 9 by Claude under the 2026-12-09
      delegation, 2026-12-10).
- [ ] Image size and cost per release and per board:
      - section sizes;
      - coroutine frame sizes;
      - interrupt entry and exit cycles;
      - GPIO write latency, and UART, SPI and I²C transaction latency;
      - the DMA setup crossover;
      - Ethernet packets per second and cycles per packet;
      - cache-maintenance cost and PCIe MMIO latency;
      - the binary delta when an unused capability is enabled.

      Measured with the PMU and, where needed, a logic analyzer.

## x86-64 and microcontrollers

- [ ] x86-64 bare metal on a real Intel NIC (the phase 13b `e1000e` or `igb` driver, or
      a close relative).
- [ ] The phase 6c platform checks on a real x86-64 machine:
      - own stack and guard page;
      - IST stacks and page permissions;
      - every memory region of a real firmware map.
- [ ] NUMA tuning on a large server.
- [ ] RP2350: the phase 8 constrained profile on the real chip, plus GPIO. Both halves:
      the Cortex-M33 cores (`qemu-cortex-m`, decision 0038) and the Hazard3 RISC-V cores
      (`qemu-riscv32`, decision 0041, from the `rp2350-riscv` branch merged 2026-12-10).
      For the RISC-V half, the assumptions QEMU cannot model are listed in
      `hal/riscv/README.md` (Xh3irq, the SIO's `mtime`).
- [ ] The GPSDO HAT (phase 13e): order the board once B7 and B8 are done (sending the
      files needs the owner's go-ahead), populate it, bring up its firmware on the
      RP2350, and answer the datasheet questions in its components' READMEs (AS6500,
      Si534x, the PIO timing, the LC99T's qErr sign and pulse, the salvage OCXO's
      output and control range). Measure its stability against the twin's predictions.
- [ ] ESP32 family bring-up. Espressif's QEMU fork models some ESP32 parts. Evaluating it
      as a development tool (a decision record) comes before this item, so the portable
      part can run in emulation first.
- [ ] SPI NOR flash on a real part (the phase 13f driver), and SD on real cards.

## Raspberry Pi

The inventory, the layer mapping and the emulated work are in phases 13b and 13f. Board order, by
dependency depth: 3B, then Zero 2 W, 4B, and 5.

- [ ] Device firmware decision record:
      - what is kept: the Raspberry Pi boot firmware up to the AArch64 entry, Wi-Fi
        firmware and NVRAM, Bluetooth patches, VL805 firmware, and RP1's Cortex-M3
        firmware;
      - where each comes from, its license, and how a composition supplies it without
        the repository holding it.

      `design/architecture.md` 10.5 already allows device firmware.
- [ ] Entry from the real firmware on each board: `config.txt`, the named 64-bit image,
      and the exception level the firmware actually hands over. On Pi 5, secondary cores
      start by PSCI if the device tree says so.
- [ ] Cortex-A72 and A76: cache geometry and the errata that matter without an OS. The
      A76 has the Armv8.2 features, behind phase 8's feature detection.
- [ ] **3B:** the `rpi-3b` composition on the board, with the LAN9514 hub and Ethernet in
      place of QEMU's CDC-ECM; the BCM peripherals verified against their models.
- [ ] **Zero 2 W:** the `rpi-zero-2w` composition, with USB Ethernet on the OTG port.
- [ ] **4B:**
      - BCM2711 interrupt wiring on GIC-400;
      - the 40-bit DMA4 channels;
      - EMMC2;
      - clocks and resets;
      - the RNG (iproc RNG200) and thermal sensor;
      - BCM2711's GPIO pull registers.

      Where QEMU 9's `raspi4b` models a block, it runs there first.
- [ ] **4B:** Broadcom STB PCIe root complex (link, windows, configuration access through
      `libraries/platform/pci`, its MSI controller) and the VL805 xHCI: the firmware call
      that reloads VL805's firmware after a PCIe reset on the revisions that need it,
      then the phase 13f xHCI driver.
- [ ] **4B:** GENET v5 Ethernet. It is documented only by Linux source, so it is written
      and tested on the board. The BCM54213PE PHY's vendor registers, beyond the generic
      Clause 22 and 45 ones, are handled the same way.
- [ ] **4B:** the `rpi-4b` composition: GIC-400, GENET with its PHY, xHCI.
- [ ] **5:**
      - BCM2712 interrupts, clocks, resets, RNG, thermal and the SD host. BCM2712 has
        no public reference manual, so its device tree is the reference;
      - the STB root complex to RP1 and to the external connector;
      - NVMe on the external connector (phase 12's `nvme`).
- [ ] **5:**
      - the phase 13f RP1 drivers on the real RP1, which checks the models;
      - Cadence GEM behind RP1, with PTP timestamps for phase 13;
      - RP1's two xHCI controllers.
- [ ] **5:** RP1 PIO as a service of RP1's Cortex-M3 firmware: configuration through its
      mailbox (the PIO registers are not reachable over PCIe), and the state-machine
      FIFOs through DMA.
- [ ] **5:** PMIC and RTC through the firmware's interface. Direct DA9091 programming is
      not publicly documented.
- [ ] **5:** the `rpi-5` composition: PCIe to RP1, GEM with its PHY, RP1 GPIO and UART,
      xHCI.
- [ ] **Wi-Fi (all four):** CYW43xx:
      - SDIO backplane transport, on the phase 13f SDIO bus;
      - chip and revision probed at run time (43430, 43436 or 43436s, 43455), since
        Zero 2 W boards differ;
      - firmware and NVRAM loading;
      - the FullMAC command and event protocol, as a packet device;
      - WPA2 and WPA3 personal through the firmware's supplicant where it has one,
        otherwise a host supplicant on phase 10's crypto.
- [ ] **Bluetooth (all four):** UART HCI transport, vendor patch download, HCI reset and
      version. L2CAP, ATT and GATT come when a use needs them.
- [ ] **Multimedia (optional, last; the least documented area).** Each item needs its
      own decision record first; the color library (`media`) is the first consumer.
      - Native display: HVS, HDMI and DSI.
      - CSI camera and ISP (PiSP and RP1's front end on 5).
      - Hardware codecs.

## Precision time

- [ ] Precision time on real boards (phase 13):
      - PPS capture from a GNSS receiver over GPIO, or NIC timestamping;
      - real oscillators (crystal, TCXO, OCXO) measured and disciplined;
      - NMEA and UBX from a real receiver.
