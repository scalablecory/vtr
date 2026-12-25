# Phase 13b: Boards on emulation (M5, with phase 13f)

The body of phase 13b, moved here on 2026-12-13 with every item ticked (agent-workability
review A7). The phase closed on 2026-12-14 (the owner;
`plan/reviews/2026-12-14-phase-closures.md`, question 5): its close conditions, the last
line and the M5 review, are M5's own, and its stub was removed. An unticked sub-item below is a gap of a ticked item:
each names the phase file that carries it.

Split on 2026-12-13 (the owner). This phase keeps the boot path, the devices the board
compositions use, the compositions and their reviews. The drivers no composition needs
are [phase 13f](../phase-13f-peripheral-drivers.md), which completes M5. The
virtual-machine items (GICv3, ACPI on Arm, virtio-console, microvm, the DHCP server) are
[phase 13g](../phase-13g-virtual-machines.md), which is not part of M5.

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

- [x] QEMU 9 or later in the development environment and CI (for `raspi4b` and the I²C
      controller), with the version recorded and the machine checks repeated.
      Done (decision 0049): QEMU 11.1.4's `qemu-system-aarch64` built from the
      verified tarball into `~/.local/opt/qemu-11.1.4`; raspi3b, raspi4b and virt boot
      on it (`design/hardware/qemu-boards.md`).
      - [x] a rebuild with pixman (xlnx-zcu102 needs it). Done (decision 0049 amended):
            Ubuntu's `libpixman-1-dev` headers, checksum-checked against the signed
            index, unpacked into `~/.local/opt/pixman-0.42.2-dev`; no root. xlnx-zcu102
            runs on QEMU 11.1.4 (`kernel_*_zcu102_qemu`).
      - [x] the other targets and `make install`. Done 2026-12-13: aarch64, arm, x86_64
            and riscv32 built (at nice 19) and installed into
            `~/.local/opt/qemu-11.1.4` with its data files; `tools/qemu/build-qemu.sh`
            reports it installed. The older profiles still use the system QEMU unless
            `VTR_QEMU_PREFIX` names this one (decision 0049).
      - [ ] CI installs it; the I²C controller check. Moved to 13f's "QEMU 11 in CI"
            item at this phase's close (2026-12-13): both need what 13b does not have (a
            push, the BSC I²C driver). `tools/qemu/build-qemu.sh` builds the pinned
            version from the checksummed tarball, and `scheduled.yml`'s last-line jobs
            build it once and cache it; neither workflow has run (not pushed). The I²C
            check waits for 13f's BSC I²C driver.
- [x] A QEMU test harness for the AArch64 machines, as `check.py -p kvm-x86_64` does for
      x86-64: boot an image on `raspi3b`, `xlnx-zcu102` and `virt`, read the serial
      log, exit with a status. (`virt` under UEFI is done in phase 8: preset
      `qemu-aarch64`, `qemu_run.py --arch aarch64`, semihosting exit.) Done (decision
      0049): preset `qemu-aarch64-kernel`, `qemu_run.py --arch aarch64-kernel --machine
      raspi3b|raspi4b|virt|xlnx-zcu102 --dtb D [--serial N] [--no-semihosting]`; the
      trees QEMU does not make are `platforms/aarch64-kernel/dts/`, compiled by
      `tools/image-builder/dts2dtb.py`.
- [x] A board validation image that prints:
      - board and SoC revision;
      - `CurrentEL`, `MPIDR_EL1`, `MIDR_EL1`, the `ID_AA64*` registers and `CNTFRQ_EL0`;
      - memory ranges and the device tree's `compatible`;
      - the interrupt controller, the PCIe link and the PCI devices;
      - SD controller and USB controller IDs;
      - the PHY ID and the firmware versions.

      It runs on each emulated machine here and on each board in phase 15. The results
      go in `design/hardware/`.

      Done: `kernel_validate` (`platforms/aarch64-kernel/demo/validate.cpp`) runs on
      raspi3b, raspi4b, virt and xlnx-zcu102 (`kernel_validate_*_qemu`); results in
      `design/hardware/qemu-boards.md`.
      - [x] the PHY ID: on xlnx-zcu102 through the GEM's MDIO port and `phy::c22_phy`
            (`kernel_validate_zcu102_qemu` expects "PHY at 23, ID 0x01410cc2 ... link up
            1000 Mb/s full duplex"); the other machines have no MAC QEMU models;
      - [x] the PCIe link state: moved to 13f's PCIe item on 2026-12-13 (the owner) and
            done there (`kernel_validate_virt_qemu` lists each PCIe port's link).

## BCM2837 on QEMU `raspi3b` (Pi 3B and Zero 2 W silicon)

- [x] Entry the way the Raspberry Pi firmware enters:
      - a 64-bit kernel image;
      - the DTB address in `x0`;
      - `CurrentEL` read, not assumed, and normalized to phase 8's exception level.

      Secondary cores are released by spin table, as the device tree's
      `enable-method` says. Phase 8's `arch-arm` (vectors, MMU, caches, generic timer,
      FP and SIMD) runs on the A53 cores, with a coherent-memory test on all four.

      Done: `platforms/aarch64-kernel` (decision 0050) is entered as an arm64 Image
      with the tree in x0, reads `CurrentEL` (EL2 on raspi3b and raspi4b, EL1 on
      xlnx-zcu102), drops to EL1, relocates itself and runs `hal/aarch64` on core 0.
      - [x] secondaries released by spin table (the tree's `cpu-release-addr`), and the
            coherent-memory test on all four cores. Done (decision 0059, proposed):
            `platforms/aarch64-kernel/src/smp.cpp` starts every core by its
            `enable-method` (spin table on raspi3b and raspi4b, entered at EL2 and
            dropped to EL1; PSCI on virt and xlnx-zcu102); `kernel_smp_*_qemu`,
            `kernel_doorbell_*_qemu` and `kernel_coherence_*_qemu` (atomic and
            spinlock counters and 300 barrier rounds on four cores, no mismatch) on all
            four machines.
      - [ ] The coherent-memory test under weak ordering, which TCG does not show: on
            an Arm host (phase 14) or a board: moved to phase 15's "Moved from 13b".
- [x] Device tree: phase 8's parser reads addresses, `dma-ranges`, interrupts and
      clocks; none are hard-coded. `devicetree`'s `cpu_reg`, `dma_address`,
      `interrupt`, `clock`, `clock_rate`, `resolve`; `platform::board::describe`.
- [x] BCM2835 interrupt controller with the BCM2836 per-core controller
      (`hal/bcm2835/intc.hpp`; `kernel_bcm_raspi3b_qemu`: the system timer's interrupt
      through both, the generic timer through the local one).
- [x] PL011 UART: the console (polling, then interrupts and DMA), implementing
      `machine::console` and a byte stream. Done: the polled console
      on raspi3b, raspi4b and virt; interrupts and the byte stream (`hal/arm`
      `pl011_stream.hpp`, decision 0059: `io::byte_stream`, BREAK as end of stream; the
      stream contract suite over two register models; `kernel_uart_*_qemu` in loopback
      and `kernel_uart_input_*_qemu` reading host input through the receive interrupt;
      fuzzed by `arm_pl011_fuzz`).
      - [ ] DMA: moved to phase 15's "Moved from 13b" item on 2026-12-13 (Claude, under
            the delegation): no QEMU wires a DMA controller to the PL011.
- [x] Mini UART (AUX): `hal/bcm2835/aux_uart.hpp`, polled; the console when the tree's
      `stdout-path` names it (`kernel_mini_uart_raspi3b_qemu`).
- [x] Firmware mailbox and property channel: memory split, clock rates, power, board
      revision, MAC address and framebuffer. Done: `hal/bcm2835/mailbox.hpp` and
      `firmware.hpp` (all but the framebuffer; the property parser fuzzed by
      `bcm2835_property_fuzz`), on raspi3b in `kernel_validate_raspi3b_qemu`.
      - [ ] The framebuffer tags: moved to 13f's framebuffer item on 2026-12-13 (the
            owner).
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
- [x] SDHOST and the Arasan SDHCI. The board's device tree says which serves the card and
      which serves Wi-Fi. Done: the Arasan SDHCI is `hal/sdhci` (decision 0080: the card
      on the SDHCI, GPIO 48 to 53 at ALT3, as the `mmc` overlay does), PIO, 32-bit
      accesses only; `sdhci_test` against a register model
      (`vtr/sdhci/testing/sim_sdhci.hpp`) with the block contract over it,
      `sdhci_status_fuzz`; on QEMU raspi3b `rpi_3b_sd_qemu` (the card identified, 337
      blocks read and checked, a write read back) and `rpi_3b_no_card_qemu`, and its
      simulated twin `rpi_3b_sd_sim` (the demo's checks, `demo/sd_check.hpp`, over the
      register model). Reviewed 2026-12-12 (P13BS-4, 8, 17 fixed: "Fixes for the
      SD/LAN95xx review" below). Moved to 13f's "Carried from 13b" on 2026-12-13 (Claude,
      under the delegation: no composition needs them):
      - [ ] SDHOST (no composition needs it while the card is on the SDHCI);
      - [ ] SDMA and ADMA.
- [x] DWC2 USB host. Device (gadget) mode for Zero 2 W's OTG port is optional.
      Done: `hal/dwc2` (decision 0070) in buffer DMA mode: control, bulk and interrupt
      transfers, cancellation, port loss, bounce buffers; `dwc2_test` against a register
      model (`vtr/dwc2/testing/sim_dwc2.hpp`), `kernel_usb_raspi3b_qemu` on QEMU raspi3b,
      `dwc2_channel_fuzz`. Reviewed 2026-12-12 (P13BU-6, 7, 9, 10 fixed: "Fixes for the
      USB/Pi review" below).
      - [ ] Split transactions, isochronous transfers and gadget mode: moved to 13f's
            "Carried from 13b" on 2026-12-13 (Claude, under the delegation: no
            composition needs them).
      - [ ] On a board: phase 15's "Moved from 13b" item.

GPIO, clocks, thermal, OTP, the DMA engine, the framebuffer and the serial buses (SPI,
I²C, I²S, PWM) are in [phase 13f](../phase-13f-peripheral-drivers.md).

## Portable buses and protocols

PCIe enumeration, xHCI, SDIO and SPI NOR are in phase 13f.

- [x] USB core:
      - enumeration and descriptors;
      - control, bulk and interrupt transfers;
      - the hub class (`usb-hub`; the LAN9514 hub on 3B).
      Done: `libraries/platform/usb` (decision 0070): enumeration and descriptors,
      control, bulk and interrupt transfers over a `host_controller` concept, the
      transfer queue, and the hub class (`hub_device`: power, port status, port reset and
      disable; no status-change endpoint, so no hot-plug); `usb_test` over a simulated
      host, hub and functions, `dwc2_test`, `usb_descriptor_fuzz`, `rpi_3b_empty_hub_qemu`
      and `rpi_3b_bench_qemu` on QEMU's usb-hub. Reviewed 2026-12-12 (P13BU-1, 3, 11, 13
      fixed; recovery after a loss re-enumerates from the root port: `recovery.hpp`).
      - [ ] The hub's status-change endpoint read (only the function's port is polled):
            moved to 13f's "Carried from 13b" on 2026-12-13 (Claude, under the
            delegation: the compositions poll the function's port and recover from the
            root port).
- [x] USB class drivers:
      - HID keyboard (`usb-kbd`), the first enumeration test;
      - mass storage under `block` (`usb-storage`);
      - CDC-ECM Ethernet as a packet device (`usb-net`). NCM, which QEMU does not model,
        gets a model from the USB class specification.
      Done: CDC-ECM as `usb::cdc::ecm_device`, an `io::packet_device` passing
      the shared packet contract over the simulated host and over the DWC2 model, and
      over usb-net on QEMU (`m1_rpi_zero_2w`, `m1_rpi_3b`). Reviewed 2026-12-12 (P13BU-2,
      4, 5, 11, 12 fixed). The HID boot keyboard is `usb::hid::keyboard` (`usb_hid_test`
      against a keyboard model; reports in `usb_descriptor_fuzz`); reviewed 2026-12-12
      (P13BS-6, 10, 11, 19 fixed). Moved to 13f's "Carried from 13b" on 2026-12-13
      (Claude, under the delegation: no composition needs them):
      - [ ] the keyboard against QEMU's `usb-kbd` (the test runner cannot send key events
            yet);
      - [ ] mass storage;
      - [ ] NCM.
- [x] SD memory card protocol under `block`: initialization, speed modes and block I/O
      on `sdhci-pci` and on `raspi3b`. Errors are command timeout, bad response, CRC and
      card removed.
      Done: `libraries/storage/sd` (decision 0080): init of version 1 and 2, SDSC and
      SDHC/SDXC cards, CSD/CID, single and multi-block I/O with CMD12 and the busy wait,
      recovery after failures and cancellation, every error above, the block contract
      (`sd_test` over a card model, `sdhci_test` behind the SDHCI model), `sd_response_fuzz`;
      on raspi3b `rpi_3b_sd_qemu`. Reviewed 2026-12-12 (P13BS-1, 2, 3, 9, 14, 15, 16
      fixed). Moved to 13f's "Carried from 13b" on 2026-12-13 (Claude, under the
      delegation: the 3B composition reads its card at default speed on raspi3b):
      - [ ] speed modes above default speed (CMD6, UHS);
      - [ ] an `sdhci-pci` composition.
- [x] LAN95xx USB Ethernet (the Pi 3B's LAN9514), against a simulated device at the USB
      transfer interface, written from Microchip's datasheet and databook. Done:
      `hal/lan95xx` (decision 0081), an `io::packet_device` over any USB host controller:
      bring-up, the address given or the EEPROM's, one frame per transfer, PHY link
      interrupts; `lan95xx_test` against a function model
      (`vtr/lan95xx/testing/sim_lan95xx.hpp`) with the packet contract at 64- and 512-byte
      packets, `lan95xx_rx_fuzz`; halted endpoints cleared, `stop()`, `idle()` and
      disconnects. Reviewed 2026-12-12 (P13BS-5, 7, 10, 11, 12, 18). Selected by the 3B's
      board build `web_app_rpi_3b_lan` (2026-12-13; the QEMU image stays on CDC-ECM, QEMU
      has no LAN95xx): `rpi_3b_lan_footprint` (LAN95xx and hub, no CDC-ECM) and its twin
      `m1_sim_rpi_3b_lan` (bring-up on hub port 1, fault rows with a cable pull through
      the PHY interrupt, `_stats`, `_idle`, `_long`, two shortages), and recovery after a
      USB loss (`m1_sim_rpi_3b_lan_usb_loss`, 2026-12-13, under the rpi-3b item).
      - [ ] What needs a board, moved to phase 15's "Moved from 13b" item at this
            phase's close: booting it, an independent check of the model, and the
            zero-length packets that rest on the USB rule, not the datasheet (P13BS-5, 7:
            decision 0081).

## Ethernet MACs and PHYs

Each implements `io::packet_device`, which the native stack runs on.

- [x] Cadence GEM on `xlnx-zcu102`. Its PTP timestamping is a refinement, since QEMU does
      not model it. The same driver serves Pi 5 behind RP1 in phase 15. Done on QEMU
      (decision 0066, proposed): `hal/cadence` `gem_device` (0.2.0); `cadence_gem_test`
      (35 cases against `vtr/cadence/testing/sim_gem.hpp`, a model of QEMU 11.1.4's GEM,
      the packet contract among them), `cadence_gem_fuzz` (forged write-backs, used bits
      anywhere, multi-buffer frames, DMA exhaustion), and `kernel_gem_zcu102_qemu` (the
      packet contract on QEMU's GEM with the PHY in loopback, frames by interrupt).
      Mutations in `hal/cadence/README.md`. Reviewed 2026-12-12 ("Review of the GEM, PHY
      and zcu102 work" below).
      - [ ] Non-coherent DMA and the transmit clock's rate, hazards in the README for
            the boards: moved to phase 15's "Moved from 13b".
- [x] MDIO bus and generic Clause 22 and 45 PHYs, against the PHY QEMU's GEM model
      answers. Link negotiation and status are reported to the stack. A PHY does not
      know whose MDIO bus it is on. Done (decision 0066, proposed): `libraries/net/phy`
      (`mdio_bus` concepts, `c22_phy`, `c45_phy`, clause 45 over 22), `phy_test` (26
      cases), `phy_registers_fuzz`; on the GEM's port in `cadence_gem_test` and on QEMU
      in `kernel_validate_zcu102_qemu`; the link reaches DHCP and mDNS in
      `m1_kernel_zcu102` (a flap through the QEMU monitor). Reviewed 2026-12-12 (below).
      QEMU's GEM answers no clause 45 frame, so clause 45 is tested on the model only.
- [x] Intel `e1000e` (82574L) and `igb` (82576) on `q35`: the first physical NIC
      drivers, closing the "first physical NICs" decision. They are verified on a real
      Intel NIC in phase 15. Done on QEMU (decision 0060, proposed): `hal/e1000`, one
      driver with a chip each, MSI-X; `e1000_test` (42 cases on both chips, the packet
      contract), `e1000_writeback_fuzz`, 19 mutations killed.
      - [ ] The reset settle delays and the 82576's EEPROM auto-read waited for (QEMU
            models neither): moved to phase 15's "Moved from 13b".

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

PMU counting, the RP1 blocks (Pi 5) and the RP2350's Xh3irq are in phase 13f.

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
        on) are fixed with no test that can fail on QEMU.
        - [ ] P13B-5 and P13B-7 verified, with RTRIG's semantics and the shortcut bits:
              phase 15's item on "the 13b review's findings only a board can show".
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

- [x] Fixes for the GEM/PHY review (each with a test that fails without it, killed with
      `tools/mutate.py` unless said otherwise; 30 mutations, 29 killed, 1 equivalent).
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
  - [x] P13BG-7: outer-shareable barriers (`dmb oshst`/`oshld`/`osh`) for the rings and
        doorbells; reasoning in `gem.hpp` and the README.
        - [ ] Verified on silicon (TCG does not reorder): moved to phase 15's "Moved
              from 13b" item on 2026-12-13 (Claude, under the delegation).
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
        64 s; `phy_test`; killed: no cap, no reset); the costs in decision 0066.
        - [ ] A test of the composition's use in `kernel.cpp` (QEMU's MDIO does not
              stick): moved to 13f's "Moved at 13b's close".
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
      domain on").
      - [ ] That the domain really powers up: on a board, with phase 15's DWC2 check
            ("Moved from 13b").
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
      loss with nothing in flight; `dwc2_test` "review P13BU-11" over the register model).
      - [ ] On QEMU or a board: unplugging usb-net from raspi3b (`device_del`) makes
            QEMU 11.1.4's DWC2 model assert in `usb_ep_get` on a channel it still
            retries after a NAK. Moved to phase 15's "Moved from 13b" item.
- [x] P13BU-12 (CDC-ECM): a transmit deadline: each send is canceled at `tx_limit` (2 s),
      counted in `tx_timeouts`, its slot free at the terminal completion; a send whose
      deadline cannot be armed is refused (`usb_test` "review P13BU-12", "deadline cannot
      be armed"; `dwc2_test` "review P13BU-12", a channel that never halts keeping its
      slot).
- [x] P13BU-13 (hub class): overlapping requests no longer share the buffer: one made
      while another is in flight fails with `no_buffer_space` (`usb_test` "review
      P13BU-13"); a composition that polls a port while it resets one retries.
      - [ ] Each request its own buffer (today the second is refused): moved to 13f's
            "Moved at 13b's close".
- [x] P13BU-14 (simulated twin of the Pi compositions): another work item (not this
      list): the twins `m1_sim_rpi_3b` and `m1_sim_rpi_zero_2w` exist; what they still
      lack is in "Each board composition passes" below.
- [x] P13BU-15: the six surviving mutations killed: the over-long discard (P13BU-5's
      test), the bMaxPacketSize0 consistency check (`usb_test` "disagree on
      bMaxPacketSize0"), a disabled-but-connected port (P13BU-10's test),
      `reap_canceled` (`dwc2_test` "canceled while every channel is busy"),
      C_PORT_CONNECTION acknowledged (`usb_test` "a hub powers its ports"), HCCHAR.LSPDDEV
      (`dwc2_test` "low-speed device", the model checking it).
- [x] P13BU-16: `host.hpp`, `dwc2.hpp`, `cdc_ecm.hpp`, `hub.hpp`, the usb, dwc2 and board
      READMEs and decision 0070 (still proposed) match the code.

## Fixes for the SD/LAN95xx review (2026-12-12)

`plan/reviews/2026-12-12-p13b-sd-lan95xx.md` (SD card driver, SDHCI, LAN95xx, the HID
keyboard, the Pi twins). Each fix has a test that fails without it, shown with
`tools/mutate.py` (linux-gcc; the mutations are listed in the READMEs).

- [x] P13BS-1 (sd): every CMD13 after a write is checked for error bits, in `prg` and
      back in `tran` (clear-on-read bits); the write succeeds only if none was seen
      (`sd_test` "programming error in a status read while the card is in prg", "... back
      in tran", "error bit a CMD13 reports during programming").
- [x] P13BS-2 (sd): CMD55 ignores ILLEGAL_COMMAND and COM_CRC_ERROR (the previous
      command's: a version 1 card's unanswered CMD8); other error bits still fail
      (`sd_test` "version 1 card reporting CMD8"; the card model sets the bit).
- [x] P13BS-3 (sd): `init()` refused while a request runs changes nothing (`sd_test`
      "init refused while a read runs").
- [x] P13BS-4 (sdhci, sd): a request submitted to a host not running (after `shutdown()`)
      completes with `closed` at the next `poll()`, canceled or not, returning its lease;
      `sd::card`'s command limit is documented as relying on a polled host, which hal/sdhci
      now always completes (`sdhci_test` "request after shutdown", "card driver over a
      shut-down host fails at once").
- [x] P13BS-5 (lan95xx): a transfer of whole packets ends with a zero-length
      packet (USB 2.0 5.8.3), no pad byte; the model requires exactly the bytes TX command
      A describes, so it no longer encodes the driver's assumption (`lan95xx_test` "ends
      with a zero-length packet", "needs two free slots").
      - [ ] A datasheet citation or a board settles it: Microchip's datasheets could not
            be fetched (microchip.com refused, mirrors not allowed), so decision 0081
            (still proposed) records the reasoning without one. The board check is in
            phase 15's "Moved from 13b" item.
- [x] P13BS-6 (hid): a usage repeated in one report is one press and one release (`usb_hid_test`
      "repeated in one report").
- [x] P13BS-7 (lan95xx): the model can leave out its RX zero-length packet
      (`rx_zlp`), and the driver then loses the frame that joined the transfer, never
      misframes one (`lan95xx_test` "without the device's zero-length packet").
      - [ ] Whether the device sends it (decision 0081, README hazard): only a LAN9514
            can say, so it moved to phase 15's "Moved from 13b" item on 2026-12-13
            (Claude, under the delegation).
- [x] P13BS-8 (sdhci): the inhibit wait is bounded in time (`inhibit_limit`, 750 ms by the
      clock `init` now takes), not polls (`sdhci_test` "inhibit_limit": 300000 polls do
      not fail it, the limit does, not before).
- [x] P13BS-9 (sd): a request that timed out or found the card gone marks it lost; the next
      one checks the card at its address and identifies it again unless it answers in
      `tran` (`reidentified`) (`sd_test` "pulled and put back where there is no card
      detect", "removed and inserted where the slot reports", "only timed out once").
- [x] P13BS-10 (hid, lan95xx): halted endpoints are cleared (CLEAR_FEATURE(ENDPOINT_HALT),
      toggle to DATA0): the keyboard's interrupt IN, the LAN95xx bulk IN (once per
      receive), bulk OUT and interrupt endpoints (`usb_hid_test` "halted endpoint is
      cleared"; `lan95xx_test` "halted bulk IN", "halted bulk OUT", "halted interrupt
      endpoint").
      - [ ] The keyboard's model checks the toggle (it does not): moved to 13f's "Moved
            at 13b's close".
- [x] P13BS-11 (hid, lan95xx): the keyboard takes interrupt endpoints of 8 to 64 bytes
      (`find_keyboard` and `start`), the LAN95xx an interrupt endpoint of 4 to 64 bytes
      (`usb_hid_test` "more than 64 bytes"; `lan95xx_test` "outside 4 to 64 bytes").
- [x] P13BS-12 (lan95xx): `stop()` refuses new work and cancels every transfer of the
      device's (sends, receives, halt clears); a `not_connected` completion marks the
      device gone (`disconnected()`) and stops it; `idle()` says when the host has
      completed everything, and `start()` refuses before that (`lan95xx_test` "stop
      cancels sends and receives", "gone from the bus"). The 3B's board build
      `web_app_rpi_3b_lan` selects the driver (twin-tested, not booted: QEMU has no
      LAN95xx); the 3B twin of the CDC-ECM image passes over it on hub port 1.
- [x] P13BS-13 (Pi twins): the USB path is shared. After the recovery work
      (P13BU-11) the twin runs the image's path type and `ecm_supervisor` (first attempt,
      then `run`), and `examples/web-app/rpi_usb.hpp`, compiled by `rpi.cpp` and
      `sim_rpi.cpp`, holds the rest the two share: the board name and path type
      (`path_for`), the bring-up's serial report, `watch_link`, and the `ecm`,
      `usb_recovery` and `dwc2` counter groups. The 3B twin's port 1 holds the
      LAN9514's Ethernet function (the lan95xx model) as on a board, and the twin checks
      the image's serial lines and the recovery counters in `/stats`. The `rpi_3b_sd` image's checks moved into
      `platforms/aarch64-kernel/demo/sd_check.hpp`, run by the new twin `rpi_3b_sd_sim`
      over the SDHCI model. Since 2026-12-13 the twin compiles the whole composition
      above the controller (`rpi_app.hpp`; `sim_rpi.cpp` removed, `watch_link` now
      `rpi_app.hpp`'s run-loop source). Every twin now runs the 30 s counter dump
      (P13B-C2 below), and the `_usb_loss` twin tests unplug the function.
      - [ ] The twin's remaining differences from the image (`sim/board_rpi.hpp`'s
            header): the controller serviced every pass (the image's on its interrupt),
            DMA through `host_dma` (no cache maintenance, no dma-ranges window), the
            power domain, tree and frame-allocator counters not modelled; the SD twin
            does not cover the GPIO routing or interrupt binding. Moved to 13f's "Moved
            at 13b's close".
- [x] P13BS-14 (sd): a failed read returns the lease as it came, partial blocks trimmed
      (`sd_test` "failed read returns the lease").
- [x] P13BS-15 (sd): CMD3's R6 status bits fail init (`sd_test` "R6 fail init").
- [x] P13BS-16 (sd): the two surviving card mutations killed (the final CMD13's errors:
      "back in tran"; APP_CMD: "CMD55 the card does not take", the model's
      `cmd55_without_app_cmd`).
- [x] P13BS-17 (sdhci): the three surviving controller mutations killed: the model holds
      the DAT line after a canceled read until it is reset ("canceled read resets the DAT
      line"), stale status before a command ("stale completion status"), an early
      Transfer Complete (`end_transfer_after`; "Transfer Complete before every block").
- [x] P13BS-18 (lan95xx): the over-long discard is tested across two filled requests and
      a tail that reads like a frame ("fills the request").
- [x] P13BS-19 (hid): POSTFail and ErrorUndefined, alone or among keys, keep the state
      ("POSTFail and ErrorUndefined"; the mutation narrowing the error range is killed).

- [ ] Benchmark numbers for sd, sdhci and lan95xx: not recorded (the machine's load was
      28 to 37 during this work); the READMEs say "to be recorded on a quiet machine".
      Moved to 13f's "Moved at 13b's close".

## Board compositions on emulation

- [x] `platforms/rpi-3b` on `raspi3b`: the M1 web application over DWC2 and CDC-ECM
      (QEMU has no LAN9514), and SD block reads. The LAN95xx driver is selected on the
      board. Done: the web application over DWC2, a usb-hub and CDC-ECM
      (`examples/web-app/rpi.cpp`): `m1_rpi_3b` and `m1_rpi_3b_shipped` (DHCP, mDNS,
      HTTP, ping in the netns lab), `rpi_3b_no_function_qemu`, `rpi_3b_empty_hub_qemu`,
      `rpi_3b_bench_qemu`, `rpi_3b_footprint`. Reviewed 2026-12-12 (P13BU-1, 3, 8 fixed).
      SD block reads: the separate `rpi_3b_sd` image (`rpi_3b_sd_qemu`, twin
      `rpi_3b_sd_sim`), and since 2026-12-13 the web image too (`rpi_sd.hpp`: the card
      identified and its first 8 blocks read at boot, the `sd` counter group):
      `m1_rpi_3b` checks the size and digest against the card image it put in the slot;
      the twin's `_usb`, `_stats` and `_no_card` the same over the SDHCI and card models.
      The twin (`m1_sim_rpi_3b`) compiles the image's composition
      (`examples/web-app/rpi_app.hpp` and `rpi_usb.hpp`, P13BS-13). The LAN95xx driver
      is selected by the board build `web_app_rpi_3b_lan` (footprint-gated and
      twin-tested, not booted: QEMU has none). Since 2026-12-13 that build recovers after
      a USB loss as the CDC-ECM build does: the same supervisor (`usb::cdc::supervisor`,
      the former `ecm_supervisor`, now generic) over the LAN95xx device (its new
      `detach()`, `gone()` and restart keeping the address), behind `hub_path` with
      `lan95xx::function_finder`; `m1_sim_rpi_3b_lan_usb_loss` unplugs the function from
      the hub model's port and plugs it back (down, up, DHCP confirmed, mDNS reprobed,
      clients served), as `m1_sim_rpi_3b_usb_loss` and `m1_sim_rpi_zero_2w_usb_loss` do
      for CDC-ECM; `rpi_3b_lan_footprint` requires the supervisor. Moved at this
      phase's close (2026-12-13):
      - [ ] the card's use after boot: to 13f's "Moved at 13b's close";
      - [ ] the link flap and a USB loss on QEMU (usb-net models no link changes; QEMU's
            DWC2 model asserts on `device_del`; both run in the twins), and the LAN9514
            build booted: to phase 15's "Moved from 13b" item.
- [x] `platforms/rpi-zero-2w` on `raspi3b`: the same silicon composed as another board,
      with no hub and USB Ethernet on the OTG port. This shows that board and silicon
      are separate. Done: the same source with no hub linked (`rpi_zero_2w_footprint`
      forbids `hub_device`); `m1_rpi_zero_2w`, `m1_rpi_zero_2w_shipped`,
      `rpi_zero_2w_no_function_qemu`, `rpi_zero_2w_bench_qemu`. Reviewed 2026-12-12
      (P13BU-3, 8 fixed). Simulated twin `m1_sim_rpi_zero_2w` (shared USB path,
      P13BS-13), with a USB loss (`m1_sim_rpi_zero_2w_usb_loss`) and a full timer heap.
      - [ ] The link flap and a USB loss on QEMU: moved to phase 15's "Moved from 13b"
            item at this phase's close (2026-12-13; both run in the twin).
- [x] An AArch64 GEM composition on `xlnx-zcu102`: the M1 web application on GIC-400 and
      GEM, as the Pi 5's network path short of RP1. Done: `examples/web-app/kernel.cpp`
      (`web_app_kernel`, `web_app_kernel_test`) passes `m1_kernel_zcu102` and
      `m1_kernel_zcu102_shipped` (DHCP, mDNS, HTTP, ping, a link flap noticed by the PHY
      poll) and `m1_footprint_kernel`. The link path (PHY bring-up, the poll, the `gem`
      and `phy` counters) is `gem_link.hpp`, shared with the twin; the poll is a run-loop
      source with a deadline, not a timer task (the timer task ended for good on a
      refused arm, so a full timer heap stopped link watching; same in the Pi watch and
      the twin's, all replaced). Twin `m1_sim_gem` (the GEM model and its PHY, the image's
      rings and pools: fault rows, `_stats`, `_idle`, `_long`, four driver-path
      shortages). `m1_kernel_zcu102_idle`: one timer and 30 PHY polls between two dumps
      (2026-12-13: 1, 31 idle waits, 30).
- [x] The x86-64 UEFI web application on `e1000e` and `igb`. Done: `m1_uefi_e1000e`,
      `m1_uefi_igb` and their `_shipped` forms (DHCP, mDNS, HTTP, ping, a link flap);
      footprint gates `m1_footprint_uefi_e1000e`/`_igb` (only its own chip, no virtio);
      simulated twins `m1_sim_e1000e`/`_igb`: the fault matrix, /stats, idle, a 60-hour
      run and the driver-path shortages (2026-12-13); the device-independent scenarios
      stay with the virtio twin (`examples/web-app/README.md`, the boards' twins).
- [x] Each board composition passes:
      - a footprint gate showing the other boards' drivers are absent;
      - its simulated twin;
      - the HAL contract suites against the models.
      Done, for the Pi boards: footprint gates `rpi_3b_footprint` and
      `rpi_zero_2w_footprint` (no virtio, Intel or GEM code; the Zero 2 W without the
      hub); ECM passes the packet contract against the DWC2 register model
      (`dwc2_test`); simulated twins `m1_sim_rpi_3b` and `m1_sim_rpi_zero_2w` compile the
      image's composition (`examples/web-app/rpi_app.hpp`, 2026-12-13; `rpi.cpp` keeps
      the platform's part) over the DWC2 model (on the 3B behind a hub model): bring-up,
      the fault rows with a cable pull, `_stats`, `_idle` (720 wakeups a minute: the ECM
      notification read every 100 ms and the supervisor's check every 250 ms), `_long`
      (10 hours, 3 flaps) and the driver-path shortages including the USB request pool.
      The 3B's LAN9514 build: `rpi_3b_lan_footprint`, twin `m1_sim_rpi_3b_lan`. The GEM
      image: `m1_footprint_kernel`, twin `m1_sim_gem`; the Intel images: done above. The
      Pi twins take a full timer heap too since P13B-C1's fix (`_exhausted_timer_heap`
      for `m1_sim_rpi_3b`, `_zero_2w` and `_3b_lan`) and a USB loss (`_usb_loss`).
      Finding P13B-C1 (2026-12-13, the Pi twins): `ecm_device::run`'s notification read
      and `ecm_supervisor::run` wait through `io::pause_until`, which yields once when no
      timer can be armed; both then retry at once (an interrupt transfer, a check), so
      the core spins, and on a board issues USB transfers back to back, for as long as
      the executor's timer heap stays full. Closed 2026-12-13: the fix is in the waits,
      not each loop. `exec::executor::wait_timer_room` suspends a task until a timer
      leaves the heap (fired or disarmed: one waiter woken per slot), and
      `io::backoff_until` (async-io, for a `timer_room_service`) waits on it when an arm
      is refused, then waits out the rest; `pause_until` keeps its yield for its protocol
      callers, which guard the untimed case themselves (README of async-io). The ECM
      read, the supervisor's waits, `hid_keyboard`'s read and LAN95xx's read use it.
      Tests (each fails with `pause_until` back, `tools/mutate.py`): `executor_test`
      (`wait for timer room`, `backoff_until with the timer heap full`), `usb_test`
      (`P13B-C1 with the timer heap full`), `usb_hid_test` (`timer heap full`),
      `lan95xx_test` (`timer heap full the notification reader`), and the Pi twins'
      `_exhausted_timer_heap` (no spins, served and dumping again after). The driver
      tests keep the heap full with `exec::testing::heap_filler` (every slot a timer
      frees taken before a task runs). With the Pi twins' fault matrix filling the heap
      too, one more fault showed: the 3B's `hub_path::present()` took a port-status
      request it could not time as a loss, and the supervisor tore down a working
      function; it now counts as present (asked again at the next check; `m1_sim_rpi_3b`
      clean link fails without it). The twins still fill at the end of a pass (a task
      re-arms in the slot its timer left).
      Finding P13B-C2 (2026-12-13, every web-app image): the 30 s counter dump was
      `while (co_await ex.sleep_for(30 s, stop))`, so the first refused timer ended it for
      good. Fixed: `web_app::report::every` (report.hpp), a loop on `io::backoff_until`,
      used by `rpi.cpp`, `uefi.cpp` and `kernel.cpp`, and run by every twin (twin.hpp):
      `_idle` counts its dumps, every `_exhausted_*` shortage checks 19 dumps in the 10
      minutes after it (the timer heap row also a refused wait: the twin takes the slot
      the dump's timer left before the dump re-arms). No other composition
      has a long-lived loop ended by a refused sleep.
      Closed with this phase (2026-12-13): every board composition has its footprint
      gate, its twin and its drivers' contract suites.
      - [x] The waits that still spin with a full timer heap, moved to 13f's "Waits
            that still spin" item at this phase's close: retaking every freed slot
            before any task runs hangs `m1_sim_exhausted_timer_heap` (passes without
            time; the protocol loops on `io::pause_until`, such as the HTTP accept
            backoff and mDNS, are the likely spinners, not isolated); the SD card's busy
            and power-up polls (`sd/card.hpp`) wait through `pause_until`, bounded by
            their deadline but a busy loop on that bound while the heap is full; and two
            failure backoffs, `examples/multicore-http` (a failing doorbell wait yields
            when its 1 ms sleep is refused) and `examples/multiqueue-echo` (a pool-empty
            sleep whose refusal is ignored).
            Superseded (2026-12-13, decision 0093, proposed): the timer heap is
            intrusive and arming cannot fail, so P13B-C1 and P13B-C2 cannot recur and
            none of these waits can spin. `wait_timer_room`, `io::backoff_until`,
            `heap_filler`, the `_exhausted_timer_heap` twin rows and the heap-full
            tests named above are removed; the drivers' tests keep their pacing checks
            without a filled heap, and `examples/multiqueue-echo` has a hosted test of
            its pool-empty wait (13f, "Waits that still spin", ticked as moot).

Decisions to close: first physical NICs (from the list in `decisions-and-risks.md`).

Exit criteria: the compositions above run in CI on QEMU, each with its simulated twin
and footprint gate, and every driver they use passes its contract suite against QEMU or
its model. Gaps of the items above that no composition needs are carried into
phase 13f at this phase's close. M5 is declared when this phase and
[phase 13f](../phase-13f-peripheral-drivers.md) are both done: every driver in the two
passes its contract suite against QEMU or its model, and phase 15's remaining items are
only those that need a board.
