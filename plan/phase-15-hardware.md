# Phase 15: Physical hardware

The last phase: final bring-up on real machines. Nothing before it depends on hardware,
and everything it brings up has already run on QEMU, in the simulator or on a cloud host.
Its items are independent and done as hardware becomes available. Each one also verifies
the hardware assumptions earlier phases recorded.

- [ ] RP2350: the phase 8 constrained profile on the real chip, plus GPIO.
- [ ] x86-64 bare metal with the first physical NIC drivers.
- [ ] Raspberry Pi Zero 2 W, 3B, 4B and 5: the components in the section below.
- [ ] ESP32 family bring-up.
- [ ] SD and raw flash drivers (the Raspberry Pi SD hosts below are the first).
- [ ] Real-hardware DMA, cache-coherency, interrupt and reset tests.
- [ ] NUMA tuning on a large server.
- [ ] The phase 6c platform checks on a real x86-64 machine: own stack and guard page,
      IST stacks, page permissions, every memory region of a real firmware map.
- [ ] Precision time on real boards (phase 13): PPS capture from a GNSS receiver over
      GPIO or NIC timestamping, real oscillators (crystal, TCXO, OCXO) measured and
      disciplined, NMEA and UBX from a real receiver.

Decisions to close: first physical NICs; Raspberry Pi HAL structure; device firmware.

## Raspberry Pi

Source: the owner's inventory `~/Documents/Research To Follow Up On/Raspberry Pi
Integration.md` (written without knowledge of this code). Every component it lists is
an item below. Hardware facts in it are leads: each driver checks them against the
datasheet, the board's device tree and the board itself before relying on them.

The boards are three platforms built on shared silicon:
- Zero 2 W and 3B: BCM2837 (Cortex-A53), the BCM2835 and BCM2836 interrupt controllers,
  USB through DWC2.
- 4B: BCM2711 (Cortex-A72), GIC-400, GENET Ethernet, PCIe to a VL805 xHCI.
- 5: BCM2712 (Cortex-A76), GIC-400, and most I/O on RP1, a second chip behind PCIe 2.0
  ×4 that is modelled as a subordinate SoC, not as Pi 5 registers.

How the note's layers map onto the repository (decision 0025):
- Semantic contracts (GPIO, UART, SPI, DMA, Ethernet, ...): portable concept libraries,
  beside `libraries/platform/machine` and `pci`.
- Silicon and IP drivers (PL011, GIC, DesignWare, GENET, GEM, LAN95xx, CYW43xx): `hal/`
  backends named for the IP, so a PL011 does not know which board holds it.
- SoC integration (bcm2837, bcm2711, bcm2712, rp1): `hal/` backends that wire IP blocks to
  addresses, interrupts, clocks and DMA ranges.
- Boards: composition roots in `platforms/`, one per board.
- Protocols above controllers (SD, SDIO, USB, NVMe, Bluetooth): portable libraries. A
  controller driver does not implement the protocol above it.

Rules for every item here:
- Each driver has a simulated register model, as its third implementation (architectural
  rule). The model has side effects (write-one-to-clear, FIFOs, DMA completion,
  interrupts) and faults on an invalid access. It runs the same contract suite as the
  board does.
- QEMU `raspi3b` (QEMU 8.2 on the development machine) models the BCM2837 interrupt
  controllers, PL011, mini UART, GPIO, the mailbox, SDHOST, SDHCI, DWC2, DMA and the RNG.
  Those drivers run there before the board. QEMU 9 adds `raspi4b`. `qemu-xhci`, emulated
  USB devices, `sdhci-pci`, NVMe and PCIe bridges on `virt` cover the portable
  protocol layers.
- Linux, Circle and other GPL sources are behavioral references only. Their code is not
  copied.
- Order of boards, by dependency depth as the note recommends: 3B first, then Zero 2 W
  (the same silicon, a different board), then 4B, then 5.

### Decisions and foundations

- [ ] Decision record: the Raspberry Pi HAL structure. It covers:
      - the layer mapping above;
      - controller and device as separate concepts for SPI, I²C, MDIO, SDIO, PCIe and USB:
        a device binding owns its chip select and configuration, and the controller
        serializes devices;
      - resource ownership as move-only values handed out by the board composition: a
        second claim fails to compile for static resources and returns an error for
        dynamic ones;
      - clocks, resets, power and pins as leases a driver holds, so no driver assumes
        someone enabled its clock;
      - compile-time and run-time pin and resource selection side by side, the cost
        following the flexibility asked for;
      - errors per semantic layer (`spi_error`, `sd_error`), never raw controller bits;
      - concept refinements for optional capabilities (a timestamping MAC, checksum
        offload, multiqueue), so a minimal device carries none of them.
- [ ] Decision record: device firmware.
      - What is kept: the Raspberry Pi boot firmware up to the AArch64 entry, Wi-Fi
        firmware and NVRAM, Bluetooth patches, the VL805 firmware the EEPROM loads, and
        RP1's Cortex-M3 firmware (PIO).
      - What it records: where each binary comes from, its license, and how a composition
        supplies it without the repository holding it.
      - The architecture already allows device firmware (`design/architecture.md` 10.5).
        Replacing it is out of scope.
- [ ] Typed register library (portable): registers and fields with access policies:
      - read-only, write-only, read-write, write-one-to-clear, write-one-to-set,
        read-to-clear and self-clearing;
      - `modify()` on a write-one-to-clear register does not compile;
      - backends: native MMIO, simulated (the register models above) and traced;
      - an assembly-level test shows that a statically selected register write
        compiles to the direct volatile store, plus only the barriers the device needs.

      It comes before the first Raspberry Pi driver. The x86-64 and virtio drivers may
      adopt it.
- [ ] Typed addresses: physical, virtual, DMA (as the device sees it), PCIe bus and
      MMIO, with no implicit conversion between them. `machine::dma_mapper` becomes a
      per-device DMA domain:
      - a mapping owns the address translation (`dma-ranges`, PCIe windows);
      - it owns the cache clean and invalidate a non-coherent device needs, and the
        validity of the device address;
      - "DMA-accessible" belongs to a device and a buffer together, not to memory.
- [ ] A validation image for each board, run first on every board and revision. It
      prints:
      - the board and SoC revision;
      - `CurrentEL`, `MPIDR_EL1`, `MIDR_EL1`, the `ID_AA64*` registers and `CNTFRQ_EL0`;
      - the memory ranges and the device tree's `compatible`;
      - the interrupt controller, the PCIe link state, the PCI devices and RP1's IDs;
      - the SD controller, the wireless chip and its revision, the PHY ID and the USB
        controller IDs;
      - the firmware versions.

      Results go in `design/hardware/`, so revision drift shows up as a diff.

### AArch64 on the boards (beyond phase 8's `virt` machine)

- [ ] Entry from the Raspberry Pi firmware:
      - a named 64-bit kernel image and `config.txt`;
      - the DTB address passed in `x0`;
      - `CurrentEL` read, not assumed, and normalized to phase 8's exception level;
      - interrupts masked until the vectors are installed.
- [ ] Phase 8's `arch-arm` on each core type:
      - exception vectors (synchronous, IRQ, FIQ, SError);
      - page tables, MAIR and TCR, the MMU and the caches and TLBs;
      - barriers and cache maintenance;
      - the generic timer at the board's `CNTFRQ_EL0`;
      - FP and SIMD enabled before compiled code can use them;
      - a coherent-memory test on all cores.
- [ ] Secondary cores started as each board's device tree says (`enable-method`): spin
      table or PSCI, then per-core stacks and state.
- [ ] Cortex-A53, A72 and A76: cache geometry from the ID registers, the errata that
      matter without an OS, and the Armv8.2 features of the A76 behind phase 8's feature
      detection.
- [ ] PMU cycle and event counting for measurement, as a `time` source.
- [ ] Image size and cost, recorded per release for each board composition:
      - `.text`, `.rodata`, `.data` and `.bss`, and template-instantiation contributions;
      - coroutine frame sizes;
      - interrupt entry and exit cycles;
      - GPIO write latency, and UART, SPI and I²C transaction latency;
      - the DMA setup crossover;
      - Ethernet packets per second and cycles per packet;
      - cache-maintenance cost and PCIe MMIO latency;
      - the binary delta when an unused capability is enabled.

      Images are built with section garbage collection, and LTO where the toolchain
      allows it.

### Platform services

- [ ] Device tree: phase 8's parser reads the firmware's DTB on all four boards.
      Addresses, `dma-ranges`, interrupts, clocks and resets are discovered, not
      hard-coded.
- [ ] Firmware mailbox and property channel (all four): the memory split, clock rates,
      power domains, board revision, MAC address and framebuffer.
- [ ] Clocks: BCM2837, BCM2711, BCM2712 and RP1. Through the mailbox where the firmware
      owns them.
- [ ] Resets: BCM2711, BCM2712 and RP1 reset controllers.
- [ ] Power domains, through the firmware where it owns them.
- [ ] Watchdog, reset and power-off, used by phase 12's operability work.
- [ ] Hardware RNG on each SoC, as the platform entropy source the architectural rules
      require.
- [ ] Thermal: the SoC sensors, RP1's temperature sensor, and the firmware's throttling
      state.
- [ ] OTP and the board revision code: board and SoC detection, checked against the
      composition.
- [ ] Pi 5 PMIC and RTC, through the firmware's interface. Direct DA9091 programming is
      not publicly documented; it waits for a vendor document.

### Interrupts

- [ ] BCM2835 interrupt controller with the BCM2836 per-core controller (Zero 2 W, 3B),
      on QEMU `raspi3b` first.
- [ ] GIC-400 (GICv2) for 4B and 5: distributor, CPU interface, SGIs for cross-core
      wakeup. It is shared with phase 8's `virt` GIC when that is configured as v2.
- [ ] RP1 interrupt aggregation, delivered to BCM2712 over PCIe MSI.

### GPIO and low-speed I/O

Each needs a portable concept library where none exists (GPIO, UART, SPI, I²C, I²S,
PWM) and contract tests that check behavior, not just `static_assert` conformance.

- [ ] GPIO, pin mux and pads, BCM2837 and BCM2711 (the 40-pin header on Zero 2 W, 3B
      and 4B):
      - digital input, output and toggle as separate concepts;
      - `take_gpio<17>()` folds to constant-offset MMIO, while `take_gpio(n)` pays for
        its index;
      - edge interrupts.
- [ ] GPIO, pin mux and pads, RP1 (Pi 5's header).
- [ ] PL011 UART on all four, the first bring-up console (polling, then interrupts and
      DMA), implementing `machine::console` and a byte stream.
- [ ] Mini UART (BCM AUX) on the three BCM283x-family boards.
- [ ] SPI: BCM SPI, BCM AUX SPI, RP1 DesignWare SSI.
- [ ] I²C: BCM BSC, RP1 DesignWare I²C.
- [ ] I²S and PCM: BCM PCM, RP1 I²S.
- [ ] PWM: BCM PWM, RP1 PWM.
- [ ] Clock outputs: BCM GPCLK, and RP1's clock outputs.
- [ ] RP1 PIO, as a service of RP1's Cortex-M3 firmware: configuration through its
      mailbox (the PIO registers are not reachable over PCIe), and the state-machine
      FIFOs through DMA.
- [ ] RP1 ADC.

### DMA

- [ ] BCM DMA engine: the legacy channels, and BCM2711's 40-bit DMA4 channels.
- [ ] RP1 DMA controller.
- [ ] DMA coherency tests on each board: device writes and reads against cache
      maintenance, through the DMA domains above.

### Storage

- [ ] BCM SDHOST controller (Zero 2 W, 3B).
- [ ] SDHCI host:
      - the Arasan controller on BCM2837;
      - EMMC2 on BCM2711;
      - BCM2712's controller;
      - `sdhci-pci` on QEMU for development.

      Which controller serves the card and which serves Wi-Fi is read from the board's
      device tree.
- [ ] SD memory card protocol (portable): initialization, speed modes and block I/O
      under phase 12's `block`. Errors are command timeout, bad response, CRC and card
      removed.
- [ ] SDIO bus and function protocol (portable), for the wireless chips.
- [ ] NVMe on Pi 5's external PCIe connector: phase 12's `nvme` over the BCM2712 root
      complex.

### PCIe

- [ ] Broadcom STB PCIe root complex (4B to VL805; 5 to RP1 and to the external
      connector):
      - link bring-up;
      - inbound and outbound windows;
      - configuration access implementing `libraries/platform/pci`'s concept;
      - its MSI controller.
- [ ] Generic PCIe enumeration (portable), developed on QEMU `virt` with bridges (with
      phase 9's ECAM):
      - bridges, bus numbering, BAR sizing and assignment, capability walk;
      - INTx, MSI and MSI-X;
      - DMA-domain attachment, link and error reporting, and downstream reset.
- [ ] RP1 endpoint layer:
      - its BARs, and the sub-device resources (UART, GPIO, SPI, I²C, Ethernet, xHCI, DMA)
        given out through the generic resource model;
      - its interrupt aggregation, resets and clocks.

### USB

- [ ] USB core (portable), tested against QEMU's emulated devices:
      - enumeration, descriptors, and control, bulk and interrupt transfers;
      - the hub class (the LAN9514 hub on 3B).
- [ ] DWC2 host on Zero 2 W and 3B, on QEMU `raspi3b` first. Device (gadget) mode on
      Zero 2 W's OTG port is optional. Pi 5 has no external DWC2 path.
- [ ] xHCI (VL805 on 4B, RP1's two controllers on 5; `qemu-xhci` for development).
- [ ] VL805 platform integration on 4B: after the PCIe reset, the firmware call that
      reloads VL805's firmware on the revisions that need it.
- [ ] First class drivers:
      - HID keyboard, the first enumeration test;
      - mass storage, under `block`;
      - CDC-ECM and NCM Ethernet, for USB Ethernet adapters on Zero 2 W.

### Ethernet

Each MAC implements `io::packet_device`, which the native stack already runs on. Hardware
timestamps, checksum offload and multiqueue are separate refinements.

- [ ] LAN9514 (LAN95xx) USB Ethernet on 3B, from Microchip's datasheet and databook.
- [ ] GENET v5 on 4B.
- [ ] Cadence GEM on 5, behind RP1. Its PTP timestamping is offered as a refinement and
      feeds phase 13.
- [ ] MDIO bus and PHYs:
      - generic Clause 22 and 45 registers;
      - the BCM54213PE specifics, checked against the hardware;
      - link negotiation and status reported to the stack.

      A PHY does not know whether its MDIO bus is GENET's or GEM's.

### Wireless and Bluetooth

- [ ] CYW43xx Wi-Fi:
      - SDIO backplane transport;
      - chip and revision probed at run time (43430, 43436 or 43436s, 43455), since
        Zero 2 W boards differ;
      - firmware and NVRAM loading (the device-firmware decision);
      - the FullMAC command and event protocol;
      - a packet device for the stack;
      - WPA2 and WPA3 personal through the firmware's supplicant where it has one,
        otherwise a host supplicant on phase 10's crypto.
- [ ] Bluetooth:
      - UART HCI transport;
      - vendor patch download;
      - HCI reset and version.

      L2CAP, ATT and GATT come later, when a use needs them.

### Multimedia (optional, last; the least documented area)

Each item gets its own decision record before work starts. The color library (`media`)
is the first consumer.

- [ ] Framebuffer through the firmware mailbox (Zero 2 W, 3B, 4B; Pi 5's display path
      differs).
- [ ] Native display: HVS, HDMI, DSI.
- [ ] CSI camera and ISP (PiSP and the RP1 front end on 5).
- [ ] Hardware codecs.

### Board compositions

Each board runs the M1 web application with its simulated twin. A footprint gate shows
the drivers of other boards are absent (the "minimal Pi 3B appliance" of
`design/architecture.md`). The HAL contract suites run on the board as the third
backend, after the model and the simulated registers.

- [ ] `platforms/rpi-3b`: PL011 console, BCM interrupts, SD, DWC2, the LAN9514 hub and
      Ethernet.
- [ ] `platforms/rpi-zero-2w`: the 3B's silicon on another board; Wi-Fi or USB Ethernet.
- [ ] `platforms/rpi-4b`: GIC-400, GENET with its PHY, PCIe and the VL805 xHCI.
- [ ] `platforms/rpi-5`: PCIe to RP1, GEM with its PHY, RP1 GPIO and UART, xHCI.
