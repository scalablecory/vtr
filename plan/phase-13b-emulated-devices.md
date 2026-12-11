# Phase 13b: Devices and boards on emulation (M5)

Goal: stand up as much of the physical-hardware work as emulation allows, so that phase
15 is final bring-up and verification, not development. The owner's direction
(2026-12-09): final hardware bring-up waits until everything else is complete, and the
work before it tests as much as possible on QEMU.

Inputs:
- The owner's Raspberry Pi inventory, `~/Documents/Research To Follow Up On/Raspberry Pi
  Integration.md`. It was written without knowledge of this code. Its hardware facts are
  leads: each driver checks them against the datasheet and the device tree.
- Phase 8: AArch64, the driver structure, typed registers and DMA domains.
- Phase 12: `block` and `nvme`.

How each driver is tested before hardware, in order of preference:
1. **A QEMU device model.** The QEMU 8.2 on the development machine covers these; each
   was checked by starting the machine with the device attached.
   - `raspi3b` (BCM2837, the Pi 3B and Zero 2 W silicon) models:
     - the BCM2835 and BCM2836 interrupt controllers;
     - PL011 and the AUX mini UART;
     - GPIO, the system timer, the mailbox and property channel;
     - CPRMAN clocks, the power-management watchdog, OTP, the RNG and thermal;
     - DMA, SDHOST, SDHCI, the framebuffer;
     - DWC2 USB, which takes `usb-net`, `usb-kbd`, `usb-storage` and `usb-hub`.
   - `xlnx-zcu102` has four Cortex-A53s, a GIC-400 and four Cadence GEM MACs. GEM is the
     MAC IP of the Pi 5.
   - `virt` and `q35` cover the rest:
     - `qemu-xhci`;
     - `sdhci-pci` with `sd-card`;
     - `nvme`;
     - PCIe root ports and bridges;
     - `e1000e` and `igb` (Intel 82574L and 82576: real NIC families);
     - SPI NOR flash models (`m25p80` family) on SSI.
   - QEMU 9 adds `raspi4b` (BCM2711 with its GIC-400) and the BCM2835 I²C controller.
2. **A simulated register model.** Used for an IP block QEMU does not model, when the
   block has a public register specification. The model is written from that
   specification, with side effects, and faults on an invalid access. The driver's
   contract suite runs against it.
3. **Neither.** Hardware only, in phase 15. This covers a block documented only by Linux
   source: a model would encode the same guesses as the driver it tests.

Linux, Circle and other GPL sources are behavioral references only; their code is not
copied.

## Tools

- [ ] QEMU 9 or later in the development environment and CI (for `raspi4b` and the I²C
      controller), with the version recorded and the machine checks repeated.
- [ ] A QEMU test harness for the AArch64 machines, as `check.py -p kvm-x86_64` does for
      x86-64: boot an image on `raspi3b`, `xlnx-zcu102` and `virt`, read the serial
      log, exit with a status. (`virt` under UEFI is done in phase 8: preset
      `qemu-aarch64`, `qemu_run.py --arch aarch64`, semihosting exit.)
- [ ] Open items of decision 0036, carried from phase 8 (the Arm cloud hosts of phase 14
      need the first two):
      - GICv3 with the ITS on `virt` (`gic-version=3`), beside GICv2 and v2m;
      - ACPI on Arm (`virt` with `acpi=on`: MADT, GTDT, MCFG, SPCR) through `acpi`;
      - an entropy fallback for cores without FEAT_RNG (virtio-rng, or EFI_RNG_PROTOCOL
        before ExitBootServices);
      - `pl011` and `gicv2` moved to their own components (`hal/arm/<block>`) when the
        `raspi3b` platform becomes their second consumer.
- [ ] A board validation image that prints:
      - board and SoC revision;
      - `CurrentEL`, `MPIDR_EL1`, `MIDR_EL1`, the `ID_AA64*` registers and `CNTFRQ_EL0`;
      - memory ranges and the device tree's `compatible`;
      - the interrupt controller, the PCIe link and the PCI devices;
      - SD controller and USB controller IDs;
      - the PHY ID and the firmware versions.

      It runs on each emulated machine here and on each board in phase 15. The results
      go in `design/hardware/`.

## BCM2837 on QEMU `raspi3b` (Pi 3B and Zero 2 W silicon)

- [ ] Entry the way the Raspberry Pi firmware enters:
      - a 64-bit kernel image;
      - the DTB address in `x0`;
      - `CurrentEL` read, not assumed, and normalized to phase 8's exception level.

      Secondary cores are released by spin table, as the device tree's
      `enable-method` says. Phase 8's `arch-arm` (vectors, MMU, caches, generic timer,
      FP and SIMD) runs on the A53 cores, with a coherent-memory test on all four.
- [ ] Device tree: phase 8's parser reads addresses, `dma-ranges`, interrupts and
      clocks; none are hard-coded.
- [ ] BCM2835 interrupt controller with the BCM2836 per-core controller.
- [ ] PL011 UART: the console (polling, then interrupts and DMA), implementing
      `machine::console` and a byte stream.
- [ ] Mini UART (AUX).
- [ ] GPIO, pin mux and pads:
      - digital input, output and toggle as separate concepts;
      - `take_gpio<17>()` folds to constant-offset MMIO, while `take_gpio(n)` pays for
        its index;
      - edge interrupts.

      There is a portable GPIO concept library with contract tests that check behavior.
- [ ] Firmware mailbox and property channel: memory split, clock rates, power, board
      revision, MAC address and framebuffer.
- [ ] Clocks (CPRMAN, or the mailbox where the firmware owns a clock); power domains
      through the firmware.
- [ ] System timer, as a second clock and timer source beside the generic timer.
- [ ] Watchdog, reset and power-off (the PM block), used by phase 12's operability
      work.
- [ ] Hardware RNG as the platform entropy source.
- [ ] Thermal sensor, and the firmware's throttling state.
- [ ] OTP and the board revision code: board and SoC detection, checked against the
      composition.
- [ ] BCM DMA engine (the legacy channels), with DMA tests against cache maintenance
      through the DMA domains.
- [ ] SDHOST and the Arasan SDHCI. The board's device tree says which serves the card
      and which serves Wi-Fi.
- [ ] DWC2 USB host. Device (gadget) mode for Zero 2 W's OTG port is optional.
- [ ] Framebuffer through the mailbox.
- [ ] BCM SPI, AUX SPI, BSC I²C, PCM and I²S, PWM and GPCLK. None is modelled in QEMU
      8.2 (the I²C controller is in QEMU 9), so each gets a register model from the
      BCM2835 peripherals manual (with its errata). These need portable SPI, I²C, I²S
      and PWM concept libraries.

## Portable buses and protocols

- [ ] Generic PCIe enumeration on `virt` with root ports and bridges (with phase 9's
      ECAM):
      - bus numbering, BAR sizing and assignment, and the capability walk;
      - INTx, MSI and MSI-X;
      - DMA-domain attachment, link and error reporting, and downstream reset.
- [ ] USB core:
      - enumeration and descriptors;
      - control, bulk and interrupt transfers;
      - the hub class (`usb-hub`; the LAN9514 hub on 3B).
- [ ] xHCI on `qemu-xhci`. On hardware it is VL805 on 4B and RP1's two controllers on 5.
- [ ] USB class drivers:
      - HID keyboard (`usb-kbd`), the first enumeration test;
      - mass storage under `block` (`usb-storage`);
      - CDC-ECM Ethernet as a packet device (`usb-net`). NCM, which QEMU does not model,
        gets a model from the USB class specification.
- [ ] SD memory card protocol under `block`: initialization, speed modes and block I/O
      on `sdhci-pci` and on `raspi3b`. Errors are command timeout, bad response, CRC and
      card removed.
- [ ] SDIO bus and function protocol, against a simulated SDIO function written from the
      SDIO simplified specification.
- [ ] SPI NOR flash (JEDEC SFDP) on QEMU's emulated flash; the raw flash item of phase
      15 starts here.
- [ ] LAN95xx USB Ethernet (the Pi 3B's LAN9514), against a simulated device at the USB
      transfer interface, written from Microchip's datasheet and databook.

## Ethernet MACs and PHYs

Each implements `io::packet_device`, which the native stack runs on.

- [ ] Cadence GEM on `xlnx-zcu102`. Its PTP timestamping is a refinement, since QEMU
      does not model it. The same driver serves Pi 5 behind RP1 in phase 15.
- [ ] MDIO bus and generic Clause 22 and 45 PHYs, against the PHY QEMU's GEM model
      answers. Link negotiation and status are reported to the stack. A PHY does not
      know whose MDIO bus it is on.
- [ ] Intel `e1000e` (82574L) and `igb` (82576) on `q35`: the first physical NIC
      drivers, closing the "first physical NICs" decision. They are verified on a real
      Intel NIC in phase 15.

## GIC-400 and the Cortex-A53 cluster on `xlnx-zcu102`

- [ ] GIC-400 (GICv2) on real-board-like wiring: distributor, CPU interface, and SGIs for
      cross-core wakeup. This is the controller of the Pi 4B and 5. It is shared with
      phase 8's `virt` GIC when that is v2.
- [ ] PMU cycle and event counting as a `time` source for measurement.

## RP1 against register models (Pi 5)

RP1's peripheral specification is public, so its blocks get models.

- [ ] RP1 endpoint layer, against a simulated RP1 on the simulated PCIe bus:
      - its BARs, and its sub-devices given out through the resource model;
      - interrupt aggregation into MSI;
      - its resets and clocks.
- [ ] RP1 GPIO, pin mux and pads.
- [ ] RP1 DesignWare SSI (SPI) and DesignWare I²C.
- [ ] RP1 PWM, I²S, clock outputs, and the ADC with its temperature sensor.
- [ ] RP1 DMA controller.
- [ ] RP2350 Xh3irq (the Hazard3 cores' external interrupt controller: `meiea`, `meipa`,
      `meifa`, `meinext`, `meicontext` CSRs) in `hal/riscv`, behind a CSR accessor a host
      model implements, as the PLIC's lines are on QEMU (moved from phase 9 by Claude
      under the delegation, 2026-12-10: QEMU does not model it).

## Board compositions on emulation

- [ ] `platforms/rpi-3b` on `raspi3b`: the M1 web application over DWC2 and CDC-ECM
      (QEMU has no LAN9514), and SD block reads. The LAN95xx driver is selected on the
      board.
- [ ] `platforms/rpi-zero-2w` on `raspi3b`: the same silicon composed as another board,
      with no hub and USB Ethernet on the OTG port. This shows that board and silicon
      are separate.
- [ ] An AArch64 GEM composition on `xlnx-zcu102`: the M1 web application on GIC-400 and
      GEM, as the Pi 5's network path short of RP1.
- [ ] The x86-64 UEFI web application on `e1000e` and `igb`.
- [ ] Each board composition passes:
      - a footprint gate showing the other boards' drivers are absent;
      - its simulated twin;
      - the HAL contract suites against the models.

Decisions to close: first physical NICs (from the list in `decisions-and-risks.md`).

Exit criteria (M5): the compositions above run in CI on QEMU, every driver in this phase
passes its contract suite against QEMU or its model, and phase 15's remaining items are
only those that need a board.
