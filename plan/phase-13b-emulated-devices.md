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
      partial (decision 0049): QEMU 11.1.4's `qemu-system-aarch64` built from the
      verified tarball into `~/.local/opt/qemu-11.1.4`; raspi3b, raspi4b and virt boot
      on it (`design/hardware/qemu-boards.md`). Open:
      - [x] a rebuild with pixman (xlnx-zcu102 needs it). Done (decision 0049 amended):
            Ubuntu's `libpixman-1-dev` headers, checksum-checked against the signed
            index, unpacked into `~/.local/opt/pixman-0.42.2-dev`; no root. xlnx-zcu102
            runs on QEMU 11.1.4 (`kernel_*_zcu102_qemu`).
      - [ ] the other targets and `make install`;
      - [ ] CI installs it; the I²C controller check.
- [x] A QEMU test harness for the AArch64 machines, as `check.py -p kvm-x86_64` does for
      x86-64: boot an image on `raspi3b`, `xlnx-zcu102` and `virt`, read the serial
      log, exit with a status. (`virt` under UEFI is done in phase 8: preset
      `qemu-aarch64`, `qemu_run.py --arch aarch64`, semihosting exit.) Done (decision
      0049): preset `qemu-aarch64-kernel`, `qemu_run.py --arch aarch64-kernel --machine
      raspi3b|raspi4b|virt|xlnx-zcu102 --dtb D [--serial N] [--no-semihosting]`; the
      trees QEMU does not make are `platforms/aarch64-kernel/dts/`, compiled by
      `tools/image-builder/dts2dtb.py`.
- [ ] Open items of decision 0036, carried from phase 8 (the Arm cloud hosts of phase 14
      need the first two):
      - GICv3 with the ITS on `virt` (`gic-version=3`), beside GICv2 and v2m;
      - ACPI on Arm (`virt` with `acpi=on`: MADT, GTDT, MCFG, SPCR) through `acpi`;
      - an entropy fallback for cores without FEAT_RNG (virtio-rng, or EFI_RNG_PROTOCOL
        before ExitBootServices);
      - [x] `pl011` and `gicv2` moved to their own components (`hal/arm/<block>`) when the
        `raspi3b` platform becomes their second consumer. Done (decision 0059): one
        component, `hal/arm` (`vtr::arm`, target `arm`), holding both.
      - The entropy fallback is also needed on `xlnx-zcu102` (A53, no FEAT_RNG, no
        BCM2835 RNG). Done there (decision 0066, proposed): `board_entropy` falls back to
        `/chosen/rng-seed`, which QEMU fills with random bytes when it loads the tree
        (`qemu_fdt_randomize_seeds`, at every reset; P13BG-2: the harness writes nothing)
        (`kernel_validate_zcu102_qemu` expects `entropy: rng-seed, 32 bytes`, which also
        shows QEMU replaced the placeholder; `aarch64_kernel_board_test` refuses a short
        seed, the placeholder, one byte repeated and a tree without one, and checks the
        wipe).
- [ ] A board validation image that prints:
      - board and SoC revision;
      - `CurrentEL`, `MPIDR_EL1`, `MIDR_EL1`, the `ID_AA64*` registers and `CNTFRQ_EL0`;
      - memory ranges and the device tree's `compatible`;
      - the interrupt controller, the PCIe link and the PCI devices;
      - SD controller and USB controller IDs;
      - the PHY ID and the firmware versions.

      It runs on each emulated machine here and on each board in phase 15. The results
      go in `design/hardware/`.

      partial: `kernel_validate` (`platforms/aarch64-kernel/demo/validate.cpp`) runs on
      raspi3b, raspi4b, virt and xlnx-zcu102 (`kernel_validate_*_qemu`); results in
      `design/hardware/qemu-boards.md`. Open:
      - [x] the PHY ID: on xlnx-zcu102 through the GEM's MDIO port and `phy::c22_phy`
            (`kernel_validate_zcu102_qemu` expects "PHY at 23, ID 0x01410cc2 ... link up
            1000 Mb/s full duplex"); the other machines have no MAC QEMU models;
      - [ ] the PCIe link state (virt's bus 0 is listed; links wait for the PCIe item).

## BCM2837 on QEMU `raspi3b` (Pi 3B and Zero 2 W silicon)

- [ ] Entry the way the Raspberry Pi firmware enters:
      - a 64-bit kernel image;
      - the DTB address in `x0`;
      - `CurrentEL` read, not assumed, and normalized to phase 8's exception level.

      Secondary cores are released by spin table, as the device tree's
      `enable-method` says. Phase 8's `arch-arm` (vectors, MMU, caches, generic timer,
      FP and SIMD) runs on the A53 cores, with a coherent-memory test on all four.

      partial: `platforms/aarch64-kernel` (decision 0050) is entered as an arm64 Image
      with the tree in x0, reads `CurrentEL` (EL2 on raspi3b and raspi4b, EL1 on
      xlnx-zcu102), drops to EL1, relocates itself and runs `hal/aarch64` on core 0.
      Open:
      - [x] secondaries released by spin table (the tree's `cpu-release-addr`), and the
            coherent-memory test on all four cores. Done (decision 0059, proposed):
            `platforms/aarch64-kernel/src/smp.cpp` starts every core by its
            `enable-method` (spin table on raspi3b and raspi4b, entered at EL2 and
            dropped to EL1; PSCI on virt and xlnx-zcu102); `kernel_smp_*_qemu`,
            `kernel_doorbell_*_qemu` and `kernel_coherence_*_qemu` (atomic and
            spinlock counters and 300 barrier rounds on four cores, no mismatch) on all
            four machines. Weak ordering is unverified under TCG (phase 14's Arm hosts).
- [x] Device tree: phase 8's parser reads addresses, `dma-ranges`, interrupts and
      clocks; none are hard-coded. `devicetree`'s `cpu_reg`, `dma_address`,
      `interrupt`, `clock`, `clock_rate`, `resolve`; `platform::board::describe`.
- [x] BCM2835 interrupt controller with the BCM2836 per-core controller
      (`hal/bcm2835/intc.hpp`; `kernel_bcm_raspi3b_qemu`: the system timer's interrupt
      through both, the generic timer through the local one).
- [ ] PL011 UART: the console (polling, then interrupts and DMA), implementing
      `machine::console` and a byte stream. partial: no DMA (QEMU wires no DMA
      controller to the PL011, so it cannot be verified here). Done: the polled console
      on raspi3b, raspi4b and virt; interrupts and the byte stream (`hal/arm`
      `pl011_stream.hpp`, decision 0059: `io::byte_stream`, BREAK as end of stream; the
      stream contract suite over two register models; `kernel_uart_*_qemu` in loopback
      and `kernel_uart_input_*_qemu` reading host input through the receive interrupt;
      fuzzed by `arm_pl011_fuzz`). Open:
      - [ ] DMA, on hardware (phase 15) or a QEMU that models it.
- [x] Mini UART (AUX): `hal/bcm2835/aux_uart.hpp`, polled; the console when the tree's
      `stdout-path` names it (`kernel_mini_uart_raspi3b_qemu`).
- [ ] GPIO, pin mux and pads:
      - digital input, output and toggle as separate concepts;
      - `take_gpio<17>()` folds to constant-offset MMIO, while `take_gpio(n)` pays for
        its index;
      - edge interrupts.

      There is a portable GPIO concept library with contract tests that check behavior.
- [ ] Firmware mailbox and property channel: memory split, clock rates, power, board
      revision, MAC address and framebuffer. partial: `hal/bcm2835/mailbox.hpp` and
      `firmware.hpp` (all but the framebuffer; the property parser fuzzed by
      `bcm2835_property_fuzz`), on raspi3b in `kernel_validate_raspi3b_qemu`. Open:
      - [ ] the framebuffer tags (with the framebuffer item).
- [ ] Clocks (CPRMAN, or the mailbox where the firmware owns a clock); power domains
      through the firmware.
- [x] System timer, as a second clock and timer source beside the generic timer
      (`hal/bcm2835/system_timer.hpp`: `system_clock`, compare channels 1 and 3 by
      interrupt).
- [x] Watchdog, reset and power-off (the PM block), used by phase 12's operability
      work (`hal/bcm2835/pm.hpp`; `kernel_reset_raspi3b_qemu`,
      `kernel_poweroff_raspi3b_qemu`). QEMU resets at once rather than counting down:
      the countdown is checked against the register model only.
- [x] Hardware RNG as the platform entropy source (`hal/bcm2835/rng.hpp` through
      `random::hardware_source`; `kernel_bcm_raspi3b_qemu`). The BCM2711's RNG200 is
      another block, not modelled by QEMU: phase 15.
- [ ] Thermal sensor, and the firmware's throttling state.
- [ ] OTP and the board revision code: board and SoC detection, checked against the
      composition.
- [ ] BCM DMA engine (the legacy channels), with DMA tests against cache maintenance
      through the DMA domains.
- [ ] SDHOST and the Arasan SDHCI. The board's device tree says which serves the card
      and which serves Wi-Fi.
- [ ] DWC2 USB host. Device (gadget) mode for Zero 2 W's OTG port is optional.
      Partial: `hal/dwc2` (decision 0070) in buffer DMA mode: control, bulk and interrupt
      transfers, cancellation, port loss, bounce buffers; `dwc2_test` against a register
      model (`tests/sim_dwc2.hpp`), `kernel_usb_raspi3b_qemu` on QEMU raspi3b,
      `dwc2_channel_fuzz`. Reviewed 2026-12-12 (P13BU-6, 7, 9, 10 fixed: "Fixes for the
      USB/Pi review" below). Gaps: split transactions, isochronous and gadget mode not
      done; untested on a board (phase 15).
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
      Partial: `libraries/platform/usb` (decision 0070): enumeration and descriptors,
      control, bulk and interrupt transfers over a `host_controller` concept, the
      transfer queue, and the hub class (`hub_device`: power, port status, port reset and
      disable; no status-change endpoint, so no hot-plug); `usb_test` over a simulated
      host, hub and functions, `dwc2_test`, `usb_descriptor_fuzz`, `rpi_3b_empty_hub_qemu`
      and `rpi_3b_bench_qemu` on QEMU's usb-hub. Reviewed 2026-12-12 (P13BU-1, 3, 11, 13
      fixed; recovery after a loss re-enumerates from the root port: `recovery.hpp`).
      Gaps: the hub's status-change endpoint is not read (only the function's port is
      polled).
- [ ] xHCI on `qemu-xhci`. On hardware it is VL805 on 4B and RP1's two controllers on 5.
- [ ] USB class drivers:
      - HID keyboard (`usb-kbd`), the first enumeration test;
      - mass storage under `block` (`usb-storage`);
      - CDC-ECM Ethernet as a packet device (`usb-net`). NCM, which QEMU does not model,
        gets a model from the USB class specification.
      Partial: CDC-ECM is done as `usb::cdc::ecm_device`, an `io::packet_device` passing
      the shared packet contract over the simulated host and over the DWC2 model, and
      over usb-net on QEMU (`m1_rpi_zero_2w`, `m1_rpi_3b`). Reviewed 2026-12-12 (P13BU-2,
      4, 5, 11, 12 fixed). Gaps: HID keyboard, mass storage and NCM not started.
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

- [x] Cadence GEM on `xlnx-zcu102`. Its PTP timestamping is a refinement, since QEMU
      does not model it. The same driver serves Pi 5 behind RP1 in phase 15. Done on QEMU
      (decision 0066, proposed): `hal/cadence` `gem_device` (0.2.0); `cadence_gem_test`
      (35 cases against `tests/sim_gem.hpp`, a model of QEMU 11.1.4's GEM, the packet
      contract among them), `cadence_gem_fuzz` (forged write-backs, used bits anywhere,
      multi-buffer frames, DMA exhaustion), and `kernel_gem_zcu102_qemu` (the packet
      contract on QEMU's GEM with the PHY in loopback, frames by interrupt). Mutations in
      `hal/cadence/README.md`. partial: adversarial review not run; non-coherent DMA and
      the transmit clock's rate are phase 15 hazards (README).
- [x] MDIO bus and generic Clause 22 and 45 PHYs, against the PHY QEMU's GEM model
      answers. Link negotiation and status are reported to the stack. A PHY does not
      know whose MDIO bus it is on. Done (decision 0066, proposed): `libraries/net/phy`
      (`mdio_bus` concepts, `c22_phy`, `c45_phy`, clause 45 over 22), `phy_test` (26
      cases), `phy_registers_fuzz`; on the GEM's port in `cadence_gem_test` and on QEMU
      in `kernel_validate_zcu102_qemu`; the link reaches DHCP and mDNS in
      `m1_kernel_zcu102` (a flap through the QEMU monitor). partial: adversarial review
      not run; QEMU's GEM answers no clause 45 frame, so clause 45 is tested on the model
      only.
- [x] Intel `e1000e` (82574L) and `igb` (82576) on `q35`: the first physical NIC
      drivers, closing the "first physical NICs" decision. They are verified on a real
      Intel NIC in phase 15. Done on QEMU (decision 0060, proposed): `hal/e1000`, one
      driver with a chip each, MSI-X; `e1000_test` (42 cases on both chips, the packet
      contract), `e1000_writeback_fuzz`, 19 mutations killed. partial: the reset settle
      delays and the 82576's EEPROM auto-read are not waited for (QEMU models neither;
      phase 15).

## GIC-400 and the Cortex-A53 cluster on `xlnx-zcu102`

- [x] GIC-400 (GICv2) on real-board-like wiring: distributor, CPU interface, and SGIs for
      cross-core wakeup. This is the controller of the Pi 4B and 5. It is shared with
      phase 8's `virt` GIC when that is v2. Done (decision 0059, proposed): `hal/arm`
      `gicv2.hpp` (SGIs, wired SPIs from the binding's specifier); the doorbell is SGI 0
      on raspi4b, virt and xlnx-zcu102 (`kernel_doorbell_*_qemu`,
      `a64_smp_doorbell_qemu`); wired interrupts through `bind_irq`: the PL011 (SPI
      121) on raspi4b, the PL011 on virt, the Cadence UART (SPI 21) on xlnx-zcu102
      (`kernel_uart_*_qemu`, `kernel_uart_input_*_qemu`). QEMU's raspi4b wires no
      system-timer or other BCM2835 GPU line to its GIC.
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

## Review of the merged 13b work (2026-12-11)

`plan/reviews/2026-12-11-p13b-devices.md`: 4 confirmed bugs, 6 plausible bugs, 3 hazard
groups, 1 performance finding, and 3 surviving mutations.

- [x] Fix the review's findings, each with a test that fails first (each mutation
      killed with `tools/mutate.py`):
  - [x] P13B-1: the PL011's masks kept while open (`arm_test`: the contract polled by
        interrupts only, a reply after a full ring; `kernel_uart_bulk_{raspi3b,raspi4b,
        virt}_qemu`: 2000 bytes written after a full 512-byte ring, then the 600-byte
        burst read). The QEMU test found a second stall: QEMU raises RX only on a
        character into an empty FIFO, so `service` clears it before draining and the port
        polls again after `room_again` (the model's `edge_rx`).
  - [x] P13B-2: secondaries entered at EL2 drop to EL1 (`kernel_smp_virt_el2_qemu`,
        `kernel_smp_zcu102_el2_qemu`, `virtualization=on`).
  - [x] P13B-3: `/memreserve/` (`devicetree` `reservation`) and `/reserved-memory` kept
        out of free memory (`board::each_free`, `aarch64_kernel_board_test`). Reserved
        memory stays in the identity map (a hazard in the platform README).
  - [x] P13B-4: `<<` and `>>` in `dts2dtb.py`, its errors without a traceback
        (`dts2dtb_test`).
  - [x] P13B-6, -8, -9, -10 fixed per the manuals against the register models (the
        Cadence status cleared before draining; the BCM2835 shortcut bits; a timed-out
        mailbox call's buffer left to the VideoCore until its answer; `compare::passed`).
        P13B-5 (the doorbell's DSB) and P13B-7 (the image invalidated before the caches go
        on) are fixed with no test that can fail on QEMU: phase 15 verifies them, with
        RTRIG's semantics and the shortcut bits.
  - [x] P13B-11: release addresses checked and duplicate cpu nodes started once;
        P13B-12: GIC init clears active and pending SGI state; P13B-13: the e1000's
        static mapping and second receive, `bind_irq`'s mark, `dma-ranges` composed over
        every bus level, and the console/port hazard documented; P13B-14: the BREAK in
        steps at polls.
  - [x] The surviving mutations (`room_again`, the mini UART FIFO clear, the Cadence FIFO
        reset) killed, and `hal/arm/README.md`'s class names fixed.

## Review of the GEM, PHY and zcu102 work (2026-12-12)

`plan/reviews/2026-12-12-p13b-gem-phy.md` (repro `...gem-phy.patch`): 2 confirmed bugs,
4 plausible bugs, 5 hazards, 1 performance finding, 6 surviving mutations.

- [ ] Fixes for the GEM/PHY review (each with a test that fails without it, killed with
      `tools/mutate.py` unless said otherwise; 30 mutations, 29 killed, 1 equivalent).
      partial: P13BG-7 can only be verified on silicon (phase 15).
  - [x] P13BG-1 (blocker): the receive restart decided after posting, from
        `RXSTATUS.BNA` (`cadence_gem_test` "a frame completed while refill posts does not
        leave the receiver stopped", the review's repro on the fixture). Killed: the
        pre-fix `refill` (also by `cadence_gem_fuzz_replay`), no restart, BNA not cleared.
        On QEMU: `kernel_gem_zcu102_qemu`, `m1_kernel_zcu102` pass.
  - [x] P13BG-2: decision 0066 (still proposed), `kernel.cpp`, `zcu102.dts`,
        `board.cpp`, `qemu_run.py` and the READMEs say QEMU randomizes every rng-seed at
        reset; `qemu_run.seeded_dtb` removed (redundant); the placeholder stays for QEMU
        to fill and for a board's bootloader. Evidence: `kernel_validate_zcu102_qemu`
        prints `entropy: rng-seed, 32 bytes` with no harness rewrite (the placeholder
        would be refused).
  - [x] P13BG-3: `board::find_gem` (status, `phy-handle`, the `pclk` clock) used by
        `kernel.cpp` and `gem_demo.cpp` (`aarch64_kernel_board_test`; killed: status
        ignored, phy-handle ignored, the wrong clock taken). `validate.cpp` still scans
        the port (it reports what is there).
  - [x] P13BG-4: the transmit start written again when frames are queued and the
        transmitter is idle (`cadence_gem_test`, the model's lost starts; killed: no
        restart, a restart while go is set).
  - [x] P13BG-5: the transmit ring reset after a transmit error (`cadence_gem_test`,
        the model's failing frame; killed: no reset). The queue base rewrite survives
        as equivalent: disabling transmit already returns the pointer to the base (QEMU,
        UG1085, the model); it stays as a defence.
  - [x] P13BG-6: a clear-on-write interrupt status written back (design configuration
        1 bit 23; `cadence_gem_test`; killed: not written back in `acknowledge` or
        `quiesce`, written back on a read-clear GEM).
  - [ ] P13BG-7: outer-shareable barriers (`dmb oshst`/`oshld`/`osh`) for the rings and
        doorbells; reasoning in `gem.hpp` and the README. partial: untestable off
        silicon (TCG does not reorder); phase 15.
  - [x] P13BG-8: the MDC divider from the pclk (`gem_config::pclk_hz`,
        `gem_mdc_divider`; the zcu102 tree's GEMs get a 100 MHz pclk; `cadence_gem_test`;
        killed: divider kept, a table row off, a pclk past the table accepted).
  - [x] P13BG-9: transmit-complete and used-bit-read interrupts enabled
        (`cadence_gem_test`; killed: either not enabled).
  - [x] P13BG-10: the model's `on_map` hook runs the device inside the driver's work;
        `cadence_gem_fuzz` writes frames back there, loses starts, fails frames and
        checks liveness after its program (seeds `seed-concurrent-refill`,
        `seed-tx-errors`; the pre-fix `refill` traps in the replay).
  - [x] P13BG-11: a seed of one byte repeated refused; the wipe tested
        (`aarch64_kernel_board_test`; killed: repeated byte taken, no wipe).
  - [x] P13BG-12: the PHY poll backs off while MDIO fails (`phy::poll_backoff`, up to
        64 s; `phy_test`; killed: no cap, no reset); the costs in decision 0066. The
        composition's use in `kernel.cpp` is not exercised by a test (QEMU's MDIO does
        not stick).
  - [x] P13BG-13 to 18: tests for the surviving mutations (`phy_test`: c45 latched drop
        and return, power-down and isolate cleared, half-duplex pause; `cadence_gem_test`:
        overrun and bus error counts, a lease with headroom, MDIO data after the frame);
        each of the review's six mutants now killed.

## Fixes for the USB/Pi review (2026-12-12)

`plan/reviews/2026-12-12-p13b-usb-rpi.md` (USB core, DWC2, CDC-ECM, the hub class, the Pi
compositions): 5 confirmed bugs, 2 contract deviations, 3 plausible hardware bugs, 4
hazards, 6 surviving mutations, documentation mismatches. Each fix has a test that fails
without it, shown with `tools/mutate.py` (linux-gcc).

- [x] P13BU-1 (USB core, hub class; `platforms/rpi-3b`): `hub_device::enumerate_port`
      disables the port of a device that failed enumeration (`disable_port`,
      ClearPortFeature(PORT_ENABLE)), and `rpi.cpp`'s port loop uses it (`usb_test`
      "review P13BU-1"; "hub disable_port").
- [x] P13BU-2 (CDC-ECM): the notification buffer is 64 bytes aligned to 64 (`dma_line`),
      sharing no line with fields the CPU writes (`usb_test` "review P13BU-2", the
      simulated host's `check_dma_lines`).
- [x] P13BU-3 (USB core; both boards): `reset_root_port` waits up to
      `root_connect_limit` (2 s) for the connect and debounces it 100 ms (`dwc2_test` and
      `usb_test` "review P13BU-3").
- [x] P13BU-4 (CDC-ECM): a STALLed bulk IN is cleared (CLEAR_FEATURE(ENDPOINT_HALT)) and
      its toggle reset, once per receive; a stalled send clears the OUT endpoint; `run`
      clears the notification endpoint (`usb_test` "review P13BU-4" and "ECM clears a
      halted ..."; `dwc2_test` "halted bulk IN/OUT", the model checking the toggles).
- [x] P13BU-5 (CDC-ECM): every transfer of an over-long frame is counted
      (`rx_discarded`), and a frame that never ends fails the receive with
      `message_too_long` after `discard_limit` transfers (`usb_test` "review P13BU-5").
- [x] P13BU-6 (DWC2): a control IN reports and commits at most wLength
      (`control_overruns`); the channel fuzz target checks it (`dwc2_test` "review
      P13BU-6").
- [x] P13BU-7 (DWC2): a bulk IN is capped at 1023 packets instead of refused
      (`dwc2_test` "review P13BU-7").
- [x] P13BU-8 (both boards): the USB power domain is switched on through the firmware
      mailbox (`bcm2835::firmware::set_power`, device 3) before the controller is touched
      (`rpi_3b_no_function_qemu`, `rpi_zero_2w_no_function_qemu` expect "usb: power
      domain on"). Partial: that the domain really powers up is phase 15's to check.
- [x] P13BU-9 (DWC2): after a port loss, and at `shutdown()`, a channel's halt is waited
      for at most `halt_polls` reads; one that never reports it is given up
      (`halt_timeouts`) and not reused while it reads enabled (`dwc2_test` "review
      P13BU-9", the model's `frozen` channels). The halt of a cancellation with the port
      up stays unbounded (the device may still write): a README hazard.
- [x] P13BU-10 (DWC2): a port disabled while connected fails running transfers
      (`dwc2_test` "review P13BU-10", the model's `disable_port`).
- [x] P13BU-11 (both boards): recovery after a USB loss. `ecm_device::detach` tears the
      function down (every transfer in flight canceled and waited for), `start` brings it
      back (same MAC and segment size only), and `cdc::ecm_supervisor` (`recovery.hpp`)
      watches `gone()` and the path's `present()` every 250 ms and re-enumerates from the
      root port's reset through `root_path` (Zero 2 W) or `hub_path` (3B) until the
      function is up; the link goes down and up for DHCP and mDNS (`usb_test` "review
      P13BU-11": a detach mid-transfer, repeated flaps, a function that comes back
      different, port and hub losses behind a hub, a function that lost its address, a
      loss with nothing in flight; `dwc2_test` "review P13BU-11" over the register model;
      not on QEMU: unplugging usb-net from raspi3b (`device_del`) makes QEMU 11.1.4's
      DWC2 model assert in `usb_ep_get` on a channel it still retries after a NAK).
- [x] P13BU-12 (CDC-ECM): a transmit deadline: each send is canceled at `tx_limit` (2 s),
      counted in `tx_timeouts`, its slot free at the terminal completion; a send whose
      deadline cannot be armed is refused (`usb_test` "review P13BU-12", "deadline cannot
      be armed"; `dwc2_test` "review P13BU-12", a channel that never halts keeping its
      slot).
- [x] P13BU-13 (hub class): overlapping requests no longer share the buffer: one made
      while another is in flight fails with `no_buffer_space` (`usb_test` "review
      P13BU-13"). Partial: a request is refused rather than given its own buffer; a
      composition that polls a port while it resets one retries.
- [ ] P13BU-14 (simulated twin of the Pi compositions): another work item (not this
      list).
- [x] P13BU-15: the six surviving mutations killed: the over-long discard (P13BU-5's
      test), the bMaxPacketSize0 consistency check (`usb_test` "disagree on
      bMaxPacketSize0"), a disabled-but-connected port (P13BU-10's test),
      `reap_canceled` (`dwc2_test` "canceled while every channel is busy"),
      C_PORT_CONNECTION acknowledged (`usb_test` "a hub powers its ports"), HCCHAR.LSPDDEV
      (`dwc2_test` "low-speed device", the model checking it).
- [x] P13BU-16: `host.hpp`, `dwc2.hpp`, `cdc_ecm.hpp`, `hub.hpp`, the usb, dwc2 and board
      READMEs and decision 0070 (still proposed: P13BU-11, 12 open) match the code.

## Virtual machines (from the gap review; Claude, under the delegation, 2026-12-11)

- [ ] virtio-console: an out-of-band channel on VMs that is not the UART, because
      debugging the network must not need the network (GAP-18).
- [ ] MicroVM targets on QEMU's `microvm` machine: the virtio-mmio transport, direct
      kernel boot (PVH on x86-64; the arm64 Image path already exists), and vsock as the
      channel to the host. Together these are what a Firecracker or Cloud Hypervisor
      guest needs (GAP-20).
- [ ] A minimal DHCPv4 server in `dhcp` (one pool, no relay, its own target), together
      with the optional gadget mode above, since a USB Ethernet gadget has to give the
      host an address (GAP-15). It would also let the lab stop borrowing dnsmasq.

## Board compositions on emulation

- [ ] `platforms/rpi-3b` on `raspi3b`: the M1 web application over DWC2 and CDC-ECM
      (QEMU has no LAN9514), and SD block reads. The LAN95xx driver is selected on the
      board. Partial: the web application over DWC2, a usb-hub and CDC-ECM
      (`examples/web-app/rpi.cpp`): `m1_rpi_3b` and `m1_rpi_3b_shipped` (DHCP, mDNS,
      HTTP, ping in the netns lab), `rpi_3b_no_function_qemu`, `rpi_3b_empty_hub_qemu`,
      `rpi_3b_bench_qemu`, `rpi_3b_footprint`. Reviewed 2026-12-12 (P13BU-1, 3, 8 fixed).
      Gaps: SD block reads, LAN95xx (not started), no link-flap test (usb-net models no
      link changes), no recovery after a USB loss (P13BU-11), no simulated twin
      (P13BU-14).
- [ ] `platforms/rpi-zero-2w` on `raspi3b`: the same silicon composed as another board,
      with no hub and USB Ethernet on the OTG port. This shows that board and silicon
      are separate. Partial: the same source with no hub linked (`rpi_zero_2w_footprint`
      forbids `hub_device`); `m1_rpi_zero_2w`, `m1_rpi_zero_2w_shipped`,
      `rpi_zero_2w_no_function_qemu`, `rpi_zero_2w_bench_qemu`. Reviewed 2026-12-12
      (P13BU-3, 8 fixed). Gaps: no link-flap test, no recovery after a USB loss
      (P13BU-11), no simulated twin (P13BU-14).
- [ ] An AArch64 GEM composition on `xlnx-zcu102`: the M1 web application on GIC-400 and
      GEM, as the Pi 5's network path short of RP1. partial: `examples/web-app/kernel.cpp`
      (`web_app_kernel`, `web_app_kernel_test`) passes `m1_kernel_zcu102` and
      `m1_kernel_zcu102_shipped` (DHCP, mDNS, HTTP, ping, a link flap noticed by the PHY
      poll) and `m1_footprint_kernel`; open: its simulated twin (a GEM variant of
      `sim.cpp`, as `m1_sim_e1000e`), and an idle test (the PHY poll is a wakeup a
      second).
- [x] The x86-64 UEFI web application on `e1000e` and `igb`. Done: `m1_uefi_e1000e`,
      `m1_uefi_igb` and their `_shipped` forms (DHCP, mDNS, HTTP, ping, a link flap);
      footprint gates `m1_footprint_uefi_e1000e`/`_igb` (only its own chip, no virtio);
      simulated twins `m1_sim_e1000e`/`_igb` (partial: the fault matrix and /stats
      only; exhaustion, idle and week scenarios stay with the virtio twin).
- [ ] Each board composition passes:
      - a footprint gate showing the other boards' drivers are absent;
      - its simulated twin;
      - the HAL contract suites against the models.
      Partial for the Pi boards: footprint gates `rpi_3b_footprint` and
      `rpi_zero_2w_footprint` (no virtio, Intel or GEM code; the Zero 2 W without the
      hub); ECM passes the packet contract against the DWC2 register model
      (`dwc2_test`). Gap: no simulated twin of the Pi compositions (the USB path is
      simulated in `usb_test`, not the whole image).

Decisions to close: first physical NICs (from the list in `decisions-and-risks.md`).

Exit criteria (M5): the compositions above run in CI on QEMU, every driver in this phase
passes its contract suite against QEMU or its model, and phase 15's remaining items are
only those that need a board.
