# Phase 13f: The drivers no composition needs, on QEMU and register models (M5)

Split from phase 13b (the owner, 2026-12-13). [Phase 13b](done/phase-13b-emulated-devices.md)
keeps the boot path, the devices the board compositions use and the compositions
themselves. This phase holds every other driver that can be stood up before hardware.
Nothing in 13b waits on an item here, and most items are independent of each other
(the order below names the exceptions), so they run in parallel, at most two build-heavy
agents at once.

13b's goal, inputs and rules apply unchanged: how each driver is tested before hardware
(a QEMU device model first, a simulated register model from a public specification
second, hardware only in phase 15), and Linux, Circle and other GPL sources as
behavioral references only.

Order within the phase (the dependencies its items state; everything else is free):
- the portable concept libraries (GPIO, SPI, I²C, I²S, PWM) come first, as one piece of
  work, since every bus driver here and RP1's are written against them;
- PCIe enumeration comes before xHCI and before the RP1 endpoint layer, which comes
  before the other RP1 blocks. This is the longest chain, so it starts first;
- BSC I²C on QEMU needs 13b's QEMU 11 item;
- clocks, thermal, OTP, the BCM DMA engine, the framebuffer, SDIO, PMU, Xh3irq and the
  TRNG wait for nothing.

Each open item's sources, register subset, model and test plan, and a recommended order,
are in [research/drivers-13f.md](../research/drivers-13f.md) (2026-12-13): read the
item's section before starting it.

## Carried from 13b

The gaps of 13b's driver items that no composition needs (moved 2026-12-13, Claude
under the delegation; each item's history is in the 13b file):

- [ ] SDHOST, the BCM2835's other SD controller (the card is on the Arasan SDHCI in
      every composition).
- [ ] SDMA and ADMA2 in `hal/sdhci` (PIO only today).
- [ ] SD speed modes above default speed (CMD6 switch, high speed; UHS where a model
      can stand for the signalling), and an `sdhci-pci` composition on `q35` or `virt`.
- [ ] DWC2 split transactions: a full- or low-speed device behind a high-speed hub.
- [ ] USB isochronous transfers (Claude, 2026-12-13: kept). USB audio is the use, and
      audio is one of the project's areas. It is testable on QEMU, so it stays out of
      phase 15. The transfer type lands in the usb core:
      - xHCI against QEMU's `usb-audio` (isochronous OUT, `-audiodev none`);
      - DWC2 against its register model, since QEMU's DWC2 has no frame timing;
      - a USB Audio Class 1 output sink for `audio_io`.

      Last among the USB items (research/drivers-13f.md, "DWC2 isochronous transfers").
- [ ] DWC2 device (gadget) mode for the Zero 2 W's OTG port, as its own item (Claude,
      2026-12-13). Start with a decision record for a device-side USB stack, a new
      portable component beside `usb`: its endpoints, its descriptors, and a CDC-ECM
      function, so the Zero 2 W can be a network device over USB. It is tested against
      a register model of DWC2's device registers and a simulated host. QEMU's DWC2 is
      host-only. Being doable on a model, it stays in M5 (condition 3).
- [ ] The USB hub's status-change endpoint read, for hot-plug on any port.
- [ ] USB classes: the HID keyboard against QEMU's `usb-kbd` (key events sent through
      the QEMU monitor), mass storage under `block` (`usb-storage`), and NCM against a
      model written from the USB class specification.

Moved at 13b's close (2026-12-13, Claude under the delegation):

- [x] Waits that still spin while the executor's timer heap is full: moot (2026-12-13).
      The executor's timer heap is intrusive and arming cannot fail (decision 0093,
      proposed), so no wait can be refused and no loop can turn a refusal into a spin;
      there is no full heap for a twin to hold. `io::backoff_until`, `wait_timer_room`,
      `heap_filler`, the `_exhausted_timer_heap` twin rows and the heap-full tests went
      with it. What stays from this item's work: `examples/multiqueue-echo`'s loop moved
      into `echo.hpp` with a hosted test (`mq_echo_test`, the pool-empty wait paced once
      a millisecond with 300 other timers armed), the async-io README's table of every
      `pause_until` caller, and the virtio twin's check that DHCP renews at most twice
      across the two-minute shortage in `m1_sim_exhausted_*` (a refused T1 wait once
      renewed 2.3 million times there).
- [ ] The Pi 3B web image uses its SD card after boot: re-detection of a card changed
      in the slot and reads served (the image reads the card's first 8 blocks at boot
      only).
- [ ] QEMU 11 in CI: the GitHub workflows (`ci.yml`, `scheduled.yml`) run once the
      owner pushes them; verify their QEMU build and cache. The I²C controller check on
      QEMU 11 comes with the BSC I²C driver below.
      - [x] The I²C controller check: `kernel_bus_raspi3b_qemu` drives QEMU 11.1.4's
            `bcm2835_i2c` (BSC1, `at24c-eeprom` on `i2c-bus.1`) through `hal/bcm2835`'s
            `bsc` driver (decision 0094).
- [ ] P13BG-12: a test of the PHY poll backoff's use in `examples/web-app/kernel.cpp`
      (`phy::poll_backoff` is tested in `phy_test`; the composition's use is not, since
      QEMU's MDIO does not stick).
- [ ] P13BU-13: each hub request its own buffer. Today one made while another is in
      flight fails with `no_buffer_space`, and a composition that polls a port while it
      resets one retries.
- [ ] P13BS-10: the HID keyboard's model checks the data toggle after a halted
      endpoint is cleared (the LAN95xx model does; the keyboard's does not).
- [ ] P13BS-13: the Pi twins' remaining differences from the image
      (`examples/web-app/sim/board_rpi.hpp`'s header): the controller serviced every
      pass (the image's on its interrupt), DMA through `host_dma` (no cache maintenance,
      no dma-ranges window), the power domain, tree and frame-allocator counters not
      modelled; the SD twin does not cover the GPIO routing or interrupt binding.
- [ ] Benchmark numbers for `sd`, `sdhci` and `lan95xx` on a quiet machine (not
      recorded: the load was 28 to 37 when they landed; the READMEs say "to be recorded
      on a quiet machine").

## BCM2837 on QEMU `raspi3b`

QEMU models the blocks of the first six items; the last has register models.

- [ ] GPIO, pin mux and pads:
      - digital input, output and toggle as separate concepts;
      - `take_gpio<17>()` folds to constant-offset MMIO, while `take_gpio(n)` pays for
        its index;
      - edge interrupts.

      There is a portable GPIO concept library with contract tests that check behavior.
      - [x] The portable GPIO concept library, `libraries/platform/gpio` (decision 0088,
            proposed, 2026-12-13). It has static and run-time pin indexes. Over
            `regs::fixed_mmio_bus`, a static pin's write is one store of a constant
            (`gpio_asm_check`). It also provides claims, digital input, output and toggle
            concepts, pin mux and pad concepts, and `mmio_pin` for set/clear/level
            layouts. Edge interrupts are an awaitable that holds only intrusive links
            across `co_await`. A simulated bank with faults passes the contract suite
            (`gpio_test`); the BCM2837 bank below is the no-OS implementation.
            - [ ] The adversarial review.
      - [x] The BCM2837 bank, `hal/bcm2835` `gpio.hpp` (decision 0092, proposed,
            2026-12-13). `gpio_bank<B, Edges>` is the no-OS implementation. It passes
            the contract suite with static and run-time pins against a register model
            (`bcm2835_gpio_test`; GPPUD's timing and write-1-to-clear are checked). In
            the AArch64 code, `take_gpio<17>()`'s write is one `str` of `#0x20000` at
            `[base, #28]` (`bcm2835_gpio_asm_check`). Pin mux and the pull are per pin;
            the pad groups are `pads<B>`. Edges are a template flag. The pin is not a
            `toggle_output`, because the block has no toggle register. It runs on QEMU
            raspi3b (`kernel_soc_raspi3b_qemu`: pins 17 and 27 driven and read back,
            ALT0, a pull). Edges, pulls and pads are checked on the register model
            only (QEMU models none of them), and on the silicon in phase 15.
            - [ ] The adversarial review.
- [ ] Clocks (CPRMAN, or the mailbox where the firmware owns a clock); power domains
      through the firmware.
      - [x] `cprman.hpp` (decision 0092): PLL and channel rates are read; the ARM's
            generators are programmed with the manual's sequence (bounded BUSY wait,
            ENAB alone, the password). The firmware's clocks and power domains go
            through `firmware.hpp` (`set_clock_rate`, `clock_state`,
            `set_power_domain`, `power_state`, `power_timing`), refused on a wrong id,
            a missing device or a state not reached. Tested against a CPRMAN model at
            QEMU's reset values (`bcm2835_soc_test`) and a firmware model
            (`bcm2835_firmware_test`). On QEMU raspi3b: the UART's rate agrees with
            the tree, and GP0 is programmed, reprogrammed and stopped. QEMU's
            SET_CLOCK_RATE echoes without effect and it answers no GET_POWER_STATE or
            timing, so those are checked on the firmware model only.
            - [ ] The adversarial review.
- [ ] Thermal sensor, and the firmware's throttling state.
      - [x] `thermal.hpp`, plus `temperature`, `max_temperature` and
            `throttled(clear)` with the sticky bits (decision 0092). Tested on the
            models. On QEMU raspi3b the sensor reads 20.178 °C (QEMU's fixed reading
            under Linux's coefficients) and the firmware reads 25 °C, limit 99 °C,
            throttled 0. QEMU's sensor and throttling are constants, so changing
            readings are checked on the models only.
            - [ ] The adversarial review.
- [ ] OTP and the board revision code: board and SoC detection, checked against the
      composition.
      - [x] `revision.hpp` (decision 0092): new- and old-style codes, the
            compatibles, MIDR part, and `check_board`. The board and SoC are checked
            against the tree and MIDR on QEMU raspi3b. The web app refuses another SoC
            and reports another board (`rpi_3b_no_function_qemu`: the board it was
            built for; `rpi_zero_2w_no_function_qemu`: another board with its SoC).
            The customer OTP rows come through the firmware.
            - Moved out (Claude, 2026-12-13, under the owner's delegation; now 13k's
              item 23, written there and run in phase 15): the raw OTP registers. They have no public description, QEMU stubs every
              one, and the firmware owns the block, so a model would only restate a
              guess (M5 condition 3: only what needs a board). Board and SoC detection
              stays here, through the documented mailbox channel.
            - [ ] The adversarial review.
- [ ] BCM DMA engine (the legacy channels), with DMA tests against cache maintenance
      through the DMA domains.
      - [x] `dma.hpp` (decision 0094): `dma_channel`, copies and DREQ-paced peripheral
            transfers, chained control blocks (lite channels' 65532 bytes, or
            `max_block_bytes`), the firmware's channels refused by the tree's mask,
            a bound, cancel and abandon with the bytes moved. `bcm2835_dma_test` runs it
            against `dma_model.hpp` (the engine and a cache model of a non-coherent
            SoC) through `machine::linear_dma_domain`: the copy arrives through a
            non-coherent domain (the control blocks and source cleaned, a dirty
            destination line not written back over the engine's bytes, the destination
            invalidated after), a coherent domain maintains nothing, a domain that
            maintains nothing is caught. On QEMU raspi3b (`kernel_bus_raspi3b_qemu`):
            a copy and a chain of three blocks through the tree's dma-ranges. QEMU has
            no DREQ pacing, lite channels or pause: the model covers them.
            - [ ] Interrupt completion (the driver is polled).
            - [ ] The model's readings (DEBUG.LITE on channels 7 to 14,
                  WAITING_FOR_OUTSTANDING_WRITES on a pause) checked on silicon (phase 15).
            - [ ] The adversarial review.
- [ ] Framebuffer through the mailbox, with the property channel's framebuffer tags
      (moved from 13b's mailbox item on 2026-12-13: `hal/bcm2835/firmware.hpp` has every
      other tag).
      - [x] `framebuffer.hpp` (decision 0092): the framebuffer is allocated in one
            message and accepted only as asked, then released on any check failure.
            Blank, pan and palette are supported. Every refusal is tested against the
            firmware model, and `bcm2835_firmware_fuzz` fuzzes the answer. On QEMU
            raspi3b a 640x480 framebuffer is drawn in four colours, and the harness
            checks it in a screendump (`qemu_run.py --screendump-after`, `--pixel`).
            QEMU has no palette mode, so the palette is checked on the model only.
            - [ ] The adversarial review.
- [ ] BCM SPI, AUX SPI, BSC I²C, PCM and I²S, PWM and GPCLK. QEMU 9 and later model SPI0
      (`hw/ssi/bcm2835_spi.c`) and the I²C controller, so `spi0.hpp` gets a raspi3b
      run (research/drivers-13f.md); the rest get a register model from the
      BCM2835 peripherals manual (with its errata). These need portable SPI, I²C, I²S
      and PWM concept libraries.
      - [x] The portable concept libraries landed (decision 0088, proposed, 2026-12-13),
            each with a simulated controller with fault injection that passes its
            contract suite:
            - `libraries/platform/spi`: mode, bit order, word size, duplex, chip-select
              polarity and timing (`spi_test`).
            - `libraries/platform/i2c`: 7- and 10-bit addresses, repeated START, and
              errors for NACK of address and data, arbitration loss, clock-stretch
              timeout and a stuck bus (`i2c_test`).
            - `libraries/platform/i2s`: back-to-back streams with underrun and overrun
              reported, I²S, justified and DSP/TDM formats, and stop (`i2s_test`).
            - `libraries/platform/pwm`: waveforms applied at period boundaries,
              supersede, and cancel restoring the old waveform (`pwm_test`).

            The in-flight operation owns the lease (async-io op slots). Waits are
            bounded, and completions come from `poll()`.
            - [ ] One implementation (simulated) so far: the drivers of this item and
                  RP1's are the no-OS ones, and the adversarial review is pending.
      - [x] BSC I²C, SPI0 and AUX SPI (decision 0094, `hal/bcm2835`): `bsc.hpp`,
            `spi0.hpp`, `aux_spi.hpp`, polled with a bound per transaction, and
            `pins.hpp` (the blocks' pin groups). Each passes its concept's contract
            suite against a register model from the manual and its errata
            (`bsc_model.hpp`, `spi0_model.hpp`, `aux_spi_model.hpp`), plus what the
            suite does not reach (the BSC's repeated START queued in time, too late, and
            after the STOP; NACK attribution across segments; dividers, DEL and CLKT;
            SPI chip-select polarity and idle time; AUX SPI's TXHOLD, 24-bit words and
            AUX_ENABLES). BSC1 runs on QEMU 11.1.4 raspi3b with `at24c-eeprom`
            (`kernel_bus_raspi3b_qemu`); QEMU makes every repeated START a STOP and
            START, so the bus shape is checked on the model only.
            - [ ] Interrupt wake-up (the drivers are polled).
            - [ ] The models' readings of the manual (decision 0094: DLEN counting a byte
                  at load, a NACK dropping a queued START, DONE write-1-to-clear, the
                  chip selects' half-clock lead and lag) checked on silicon (phase 15).
            - [ ] The adversarial review.
      - [ ] PCM/I²S: a driver and register model for the PCM block (the `i2s` concept).
      - [ ] PWM: a driver and register model for the PWM block (the `pwm` concept).
      - [ ] GPCLK: GP0 to GP2 as a clock output (CPRMAN's `set_rate` programs them; the
            pin groups are in `pins.hpp`).
- [ ] 5. PL011 DMA through the BCM DMA engine, against a register model of the engine
      (moved from 13b's hardware list).

## Portable buses and protocols

- [ ] Generic PCIe enumeration on `virt` with root ports and bridges (with phase 9's
      ECAM):
      - bus numbering, BAR sizing and assignment, and the capability walk;
      - INTx, MSI and MSI-X;
      - DMA-domain attachment, link and error reporting, and downstream reset.

      Landed (decision 0090, proposed): `pci::assign` and `topology<N>`, `pcie.hpp`
      (link, errors and AER, bounded secondary bus reset), MSI, the extended capability
      walk, `pci::testing::sim_config`, `devicetree::blob::map_interrupt`, the kernel
      platform's `pci_config`/`pci_resources`/`pci_bind_intx`/`pci_dma`;
      `pci_test` (topology, capability, MSI, link, AER, reset cases), `pci_topology_fuzz`,
      `kernel_pci_virt_qemu` (15 functions behind root ports, a PCIe-to-PCI bridge, a
      PCI bridge and a switch; INTx, MSI, MSI-X; reset and restore),
      `kernel_pci_aer_virt_qemu` (an injected error through a switch to the root port),
      `kernel_pci_footprint`.
      `partial: the adversarial review is not run`;
      `partial: the DMA domain is the identity, coherent one only (no IOMMU; refused when
      the tree has one)`;
      `partial: AER is exercised on QEMU from ports only (QEMU's endpoints cannot send
      error messages); uncorrectable errors and the header log are tested on the
      simulated space only`;
      `partial: no hot plug, ARI, SR-IOV or expansion ROMs (decision 0090)`;
      `partial: only the kernel-image platform composes it; the UEFI platforms keep
      firmware's assignment (read-only pci::enumerate)`.

  - [x] The PCIe link state in the board validation image (`kernel_validate`: every
        function enumerated and the link of each PCIe port listed,
        `kernel_validate_virt_qemu` with two root ports), with the result in
        `design/hardware/qemu-boards.md` (moved from 13b's validation item on
        2026-12-13).
- [ ] xHCI on `qemu-xhci`. On hardware it is VL805 on 4B and RP1's two controllers on 5.

      Landed (decision 0091, proposed): `hal/xhci` (`vtr::xhci::host`, the usb core's
      `host_controller` and `root_hub`): bring-up with bounded waits, DCBAA, scratchpads,
      the command ring, one interrupter with its ERST (MSI-X, MSI, INTx or polling), USB 2
      and USB 3 ports with PSI speeds, Enable Slot, Address Device, Configure Endpoint and
      Evaluate Context mapped from the core's enumeration, transfer rings with link TRBs,
      residue, short packets, stalls (Reset Endpoint, Set TR Dequeue), babble and
      transaction errors, cancellation by Stop Endpoint keeping the lease, hubs (route
      string, hub and TT fields; `usb::hub_device` enumerates full speed behind high
      speed through `translates_transactions`), 32- and 64-byte contexts; the usb core
      learns super speed and the 512-byte 09h control endpoint.
      `xhci_test` (50 cases, 27 of 27 mutations killed, on the register model `tests/sim_xhci.hpp`), `xhci_event_fuzz`,
      `xhci_bench`, `xhci_example`, `kernel_xhci_net_virt_qemu` (usb-net ARP to 10.0.2.2
      and usb-storage enumerated at super speed), `kernel_xhci_kbd_virt_qemu`,
      `kernel_xhci_hub_virt_qemu`, `kernel_xhci_footprint`, `kernel_xhci_dwc2_footprint`,
      `kernel_xhci_demo_footprint`.
      `partial: the adversarial review is not run`;
      `partial: isochronous endpoints, streams, USB 3 hubs, link power management,
      suspend and remote wakeup, and more than one interrupter or event ring segment are
      not supported (decision 0091)`;
      `partial: no mass-storage class driver (usb-storage is enumerated only)`;
      `partial: scratchpads, 64-byte contexts, port power switching and legacy handoff are
      tested on the register model only (QEMU has none of them)`;
      `partial: VL805's firmware load is written in 13k (item 12); RP1 and VL805 on hardware are phase 15`;
      `partial: only the kernel-image platform composes it`.
- [ ] SDIO bus and function protocol, against a simulated SDIO function written from the
      SDIO simplified specification.
- [ ] SPI NOR flash (JEDEC SFDP) on QEMU's emulated flash; the raw flash item below
      starts here.
- [ ] Raw flash and a power-loss-safe filesystem for it, compatible with littlefs. These
      are the storage for M3's constrained targets, which have flash and no block
      device. The flash contract has three implementations: memory with power cuts, 13f's
      SPI NOR on QEMU, and RP2350 QSPI against its model. A decision record comes first
      (gap review GAP-7).

## Measurement

- [ ] PMU cycle and event counting for measurement, as a counter concept of its own (a
      cycle count is not a `time::clock`; research/drivers-13f.md).

## Precision-time hardware

Moved from 13k on 2026-12-14 (the owner; the 13f, 13k and 15 boundary in
`plan/rules.md`): GPIO PPS capture and the GEM's TSU are public registers (UG1085, the
RP1 datasheet).

- [ ] 6. Precision-time hardware drivers behind the timestamp-source HAL, against register
      models:
      - GPIO PPS capture on each board;
      - the GEM's PTP timestamps (ZynqMP, and RP1's GEM on the Pi 5).

      Moved from phase 13's "hardware timestamps come in phase 15".

## RP1 against register models (Pi 5)

RP1's peripheral specification is public, so its blocks get models.

- [ ] From 13k's item 16 (**5, RP1:**, moved 2026-12-14; PIO stays in 13k):
      - the GEM behind RP1, with PTP timestamps (item 6): ETH_CFG's TSU registers are in
        the public RP1 datasheet, and the GEM's 1588 registers in UG1085;
      - RP1's two USB controllers, DWC3 v3.30b in host mode. The DWC3 path runs first on
        QEMU `xlnx-zcu102`, whose DWC3 with xHCI sits at 0xfe200000. vtr's zcu102 tree
        gains its USB node for that;

- [x] RP1 endpoint layer, against a simulated RP1 on the simulated PCIe bus:
      - its BARs, and its sub-devices given out through the resource model;
      - interrupt aggregation into MSI;
      - its resets and clocks.

      `hal/rp1` (decision 0097): `identify`, `map_bars`, `chip::claim` handing each block
      out once as a `peripheral` (registers, 2.4's aliases, clock, system address,
      sources), one MSI-X vector per source routed to a platform line with IACK for level
      sources, polled without MSI-X, whole-chip reset through `stop`, the root port's
      secondary bus reset and `firmware_wait`; `pll_lock` (bounded, old setting restored
      on timeout) and the generator functions. The simulated RP1
      (`vtr/rp1/testing/rp1_model.hpp`) is the framework the other RP1 blocks' models
      attach to. `rp1_test` (49 cases), `rp1_fuzz`, `tests/mutations.json`.
      - [ ] RP1's RESETS block: no public register description; blocks reset through
            their own drivers, the chip through the secondary bus reset.
      - [ ] The clock generators' parent tables and frequency counter (not public): a
            block's rate comes from the chip's table, which the composition corrects.
      - [ ] `platform::pci_dma` offering RP1's translating, non-coherent DMA domain, for
            RP1's own DMA and USB to reach host memory; the BCM2712 MIP as the lines is
            13k item 15.
      - [ ] Benchmark numbers on a quiet machine.
      - [ ] The adversarial review.
- [x] RP1 GPIO, pin mux and pads.

      `hal/rp1`'s `gpio.hpp` (decision 0088's concepts over decision 0097's blocks):
      `claim_gpio` takes IO_BANK0, SYS_RIO0 and PADS_BANK0 together; `gpio_bank` gives
      bank 0's 28 pins once (static and run-time), RIO outputs set, cleared and toggled
      through 2.4's aliases in one store (`rp1_gpio_asm_check`), Table 4's functions per
      pin with its empty cells refused, every pad field and the overrides, VOLTAGE_SELECT
      from the composition; edge and level interrupts per pin through IO_BANK0's MSI-X
      vector with IACK (or polled), a level wait's interrupt on only while it waits. The
      register model (`tests/gpio_model.hpp`) marks what rests on Linux's behaviour.
      `rp1_gpio_test` (27 cases: the GPIO contract with static pins polled and run-time
      pins over MSI-X, and 25 more), `rp1_gpio_asm_check`, `rp1_gpio_fuzz`, two cases in
      `rp1_bench`, 36 mutations in `tests/mutations.json`.
      - [ ] GPIO banks 1 and 2: "reserved for internal use" (3.1), not driven.
      - [ ] Filtered and debounced interrupts (F_M counts IO_BANK0 ticks: needs the TICKS
            block, 3.8).
      - [ ] Benchmark numbers on a quiet machine.
      - [ ] The adversarial review.
      - [ ] A `level_input` concept in decision 0088 (a one-shot wait for a level, its
            interrupt on only while waiting), taken from `rp1::gpio_bank::pin::wait_level`
            (decision 0097 item 8) and implemented by BCM2835's GPHEN/GPLEN, with a case
            in the GPIO contract suite.
      - [ ] The edge lost between STATUS's read and IRQRESET (README, "Known hazards"):
            read RIO_IN after IRQRESET and, when it differs from the level the delivered
            edge implies, deliver the missed edge if armed. One more PCIe read per
            delivering pin; catches an odd number of lost edges, never an even number.
- [x] RP1 DesignWare SSI (SPI) and DesignWare I²C.

      A new `hal/designware` (decision 0098): DW_apb_i2c and DW_apb_ssi as decision 0088's
      I²C and SPI controllers over any `regs::bus`, bounded in time. I²C: 7-bit, standard,
      fast and fast-plus rates, NAK on the address and on data (bytes moved from
      TX_FLUSH_CNT), arbitration loss, a bounded stretch, a stalled block, the bus clear
      (nine pulses and a STOP) through recovery lines. SPI: modes 0 to 3, 4 to 32-bit words,
      native selects for one FIFO burst, GPIO selects past the FIFO with setup, hold and
      idle times; polled or by interrupt. Register models, virtual clock and drive loop in
      `testing/`. `hal/rp1`'s `i2c_block`, `spi_block`, `i2c_gpio_lines` (bus clear through
      bank 0's overrides) and `spi_gpio_selects`; SPI4 and SPI7 refused. `rp2350` takes its
      DW_apb_i2c map and SCL counts from it. Tests: `designware_i2c_test` (19),
      `designware_ssi_test` (16), `rp1_i2c_test` (8), `rp1_spi_test` (9): both contracts
      against both models, polled and by interrupt or MSI; `designware_fuzz` with seeds;
      mutations in `hal/designware/tests/mutations.json` and `hal/rp1/tests/mutations.json`.
      - [x] DMA for SSI: landed with the RP1 DMA item (`ssi_dma.hpp`).
      - [ ] DMA for I²C (IC_DMA_CR, IC_DMA_TDLR, IC_DMA_RDLR and the model's handshakes).
      - [ ] `rp2350`'s synchronous `i2c_master` ported onto `designware::i2c_controller`
            (its poll-count bounds stay until then).
      - [x] The two copies of the submission queue extracted to async-io's
            `vtr/io/op_queue.hpp` (`io::op_queue`), which both already used through
            `op_table`; tested by `async_io_test` ("an op queue keeps submission order"),
            three mutations in its `tests/mutations.json`.
      - [ ] The SSI driver clears CTRLR0's SSTE (bit 24) explicitly, and the model gains an
            SSTE-at-reset option with a test: a DW_apb_ssi 4.x with SSTE set pulses SS_n
            between words in modes 0 and 2, so a native-select burst would not hold its
            select. SSTE goes on the "To verify on hardware" list (the self-review).
      - [ ] `rp1::spi_block` refuses a `native_selects` count above the instance's rather
            than capping it.
      - [ ] Benchmark numbers on a quiet machine.
      - [ ] The adversarial review.
- [x] RP1 PWM, I²S, clock outputs, and the ADC with its temperature sensor.

      `hal/rp1`: `pwm.hpp` (the PWM blocks as decision 0088's PWM controller, trailing-edge
      mode, polarity and enables), `gpclk.hpp` (`clock_output`: the GPCLK outputs on the
      clock tree's 16.16 dividers, Table 4's pins), `adc.hpp` (the ADC and its temperature
      sensor as decision 0099's ADC controller: one-shot reads, paced captures through the
      FIFO with lost samples reported, the sensor's reading in millicelsius) and `i2s.hpp`
      (`i2s_block`: I2S0 in the controller role, I2S1 and I2S2 as targets, clk_i2s from the
      clock tree; `i2s_pin_function`). A new `libraries/platform/adc` (decision 0099): the
      ADC concept, a simulated converter and the contract suite. `hal/designware` 0.2.0:
      DW_apb_i2s as decision 0088's I²S controller (I²S format, stereo, 16, 24 and 32-bit
      samples, both roles, by interrupt or poll, underrun and overrun reported as
      `discontinuity` and counted, every wait bounded) with its register model in
      `testing/`. async-io's `io::op_queue` replaces designware's and bcm2835's copies.
      Tests: `rp1_pwm_test` (17), `rp1_adc_test` (14), `rp1_i2s_test` (7), `adc_test` (8),
      `designware_i2s_test` (21), GPCLK in `rp1_test`; `rp1_adc_fuzz` and `designware_fuzz`
      with seeds; mutations in the `tests/mutations.json` of rp1, designware, adc and
      async-io, all killed.
      - [ ] PWM's other modes (leading edge, phase-correct, PDM, PPM, the serialisers), the
            duty FIFO and its DMA, BIND and COMMON_RANGE, the sigma-delta modulator, PHASE
            offsets between channels.
      - [ ] GPCLK as an input (frequency counting).
      - [ ] The ADC's RROBIN and DMA, and the temperature sensor's calibration.
      - [ ] I²S DMA; the left-justified, right-justified and DSP formats; channels 1 to 3
            (TDM over more data lines); WLEN 12 and 20; SCLKG clock gating.
      - [ ] Benchmark numbers on a quiet machine (rp1, adc, designware).
      - [ ] The adversarial review.
- [x] RP1 DMA controller.

      `hal/designware` 0.3.0: DW_axi_dmac (`axi_dmac.hpp`: channels claimed with their
      linked-list items, memory to memory and handshake-paced peripheral transfers, chains
      split at `max_block_items`, completion by interrupt or poll, errors and a dropped
      link as `fault`, a bounded stop with the abort fallback, a wedged channel kept out of
      use, generation-checked tickets, decision 0095's barriers), `axi_dma_queue.hpp` (a
      lease queue on one channel with a bound and cancel, a wedged channel's leases kept),
      and the SPI controller's DMA path (`ssi_dma` concept, `ssi_axi_dma`: DMACR, DMATDLR,
      DMARDLR, the FIFO filled before SER, a native select carrying any length); the
      register model `axi_dmac_model`, the SSI model's DMA registers and handshakes,
      `lockstep`. `hal/rp1` 0.5.0: `dma.hpp` (`dma_block`, `sram_domain` over BAR2 at the
      SRAM's system address, the DREQ table, `ssi_dma_for`), `spi_block`'s DMA path, the
      model's `device_access`. DMA runs within RP1's SRAM: the translating `pci_dma`
      domain is not built. Tests: `designware_dma_test` (25), `designware_ssi_dma_test`
      (16), `rp1_dma_test` (6); DMA inputs in `designware_fuzz` with seeds; mutations in
      both components' `tests/mutations.json`, all killed.
      - [ ] I²S DMA: designware's I²S controller uses TFCR as its probe of what has left
            the FIFO, and DMA's handshake reads the same threshold; it needs per-block
            progress from the channel (written-back items while running) and a completion
            rule for DMA writes. The DREQ numbers are in `rp1/dma.hpp`. The design (from the
            self-review): a parallel DMA path with a fixed TFCR watermark while the chain
            runs, progress read from the chain, then a bounded wait at TFCR 0 for the last
            frames; about the size of the SSI DMA part.
      - [ ] Host memory: `platform::pci_dma`'s translating, non-coherent domain (13k item
            15), then `dma_block` over it as well as the SRAM.
      - [ ] One DMA engine concept shared by `bcm2835::dma` and `designware::axi_dmac` (the
            queues are mirrored in shape), with a contract suite: a `dma_engine` concept in
            `libraries/platform` beside `machine::dma_domain`, and a `dma_queue<Engine,
            Clock, Depth>` holding the lease queue, time bound, completion and quarantine;
            `bcm2835::dma` gains the quarantine it lacks.
      - [ ] Benchmark numbers (a copy and an SPI transfer over DMA) on a quiet machine.
      - [ ] The adversarial review.

## RP2350

- [ ] RP2350 Xh3irq (the Hazard3 cores' external interrupt controller: `meiea`, `meipa`,
      `meifa`, `meinext`, `meicontext` CSRs) in `hal/riscv`, behind a CSR accessor a host
      model implements, as the PLIC's lines are on QEMU (moved from phase 9 by Claude
      under the delegation, 2026-12-10: QEMU does not model it).
- [ ] The RP2350 TRNG against a register model, as the constrained profile's entropy
      source (moved from phase 10's entropy item on 2026-12-13). The constrained
      profiles have no TRNG under QEMU (the AN505 has none; Hazard3 has no Zkr), so
      until this lands their compositions have no hardware entropy source.

Exit criteria (M5, with phase 13b's): every driver in this phase and in 13b passes its
contract suite against QEMU or its model, and phase 15's remaining items are only those
that need a board.
