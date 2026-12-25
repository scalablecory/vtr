# Phase 13f's remaining drivers: register facts and test plans

A brief per open item of [phase 13f](../plan/phase-13f-peripheral-drivers.md), so that each
worker starts with its sources, register subset, model and test plan written, rather than
spending its build slot reading datasheets. Each section is a starting point, not a
decision: the worker reads the cited sections itself before relying on a fact, and its
decision record settles what this note leaves open.

- **Observed:** 2026-12-13, at main `baabb5c7`. QEMU 11.1.4 source
  (`~/.local/src/qemu-11.1.4`, the build the raspi3b tests use from `~/.local/opt`; the
  system QEMU is 8.2.2). Linux references are kernel.org master and raspberrypi/linux
  `rpi-6.12.y` as of that date.
- **Sources:** per group, at the head of each group below, with sections, tables and
  `file:line`. The primary ones: BCM2835 ARM Peripherals (06 Feb 2012); RP1 Peripherals
  (build 2023-11-07, b9b6f74); RP2350 datasheet (release 9); SD Physical Layer Simplified
  6.00, SD Host Controller Simplified 2.00, SDIO Simplified 3.00; USB 2.0, HID 1.11, MSC
  BOT 1.0, CDC NCM 1.0, xHCI 1.2; Arm ARM DDI 0487 (PMU), Arm SMMUv3 IHI 0070. Linux and
  U-Boot drivers are behavioural references only (from scratch: read, never copied).
- **Reproduced:** no. Nothing was built or run; QEMU behaviour is read from its source.
  The claims marked "unverified" or "a lead" are not checked first-hand. Sizes (S, M, L)
  are estimates from the scope, not measured.

Not read, and to be read by the worker first: elinux.org's "BCM2835 datasheet errata"
(the fetch was refused in this session); SD Host Controller 4.20 (sdcard.org refuses
automated downloads; section numbers here are from 2.00); JESD216 (JEDEC registration).

## Recommended order across the phase

At most two build-heavy workers at once. Lanes, each in order; a lane's next item starts
when a slot frees:

1. **RP1 (the longest chain, start first):** endpoint layer (L; it also builds the
   kernel platform's translating, non-coherent DMA domain and the model framework every
   RP1 block plugs into) → GPIO (M) → in parallel SSI (M), I²C (M), DMA (L), PWM + clock
   outputs (M), ADC (S) → I²S (M, after DMA).
2. **BCM2835:** DMA interrupt completion (S-M; proves bind, clear, rearm) → bus interrupt
   wake-up plus the SPI0 QEMU run (M) → PCM/I²S (L; needs streaming in `dma.hpp` and a
   peripheral-driven DREQ in `dma_model`). GPCLK (S) and PWM (M) are free.
3. **SD (one at a time: they share `sd.hpp`, `sdhci.hpp`, `sim_sdhci.hpp`):** SDMA/ADMA2
   with the `sdhci-pci` composition on `virt` (M-L) → speed modes (M; UHS as its own
   sub-item) → SDHOST (M; may overlap the speed item if it implements only legacy and
   high speed) → SDIO (L, last). The Pi 3B card-after-boot item is free.
4. **USB:** P13BU-13 (S) → hub status-change endpoint (M). Free: the HID remainder (S),
   mass storage (M), NCM (M), DWC2 split transactions (L). Isochronous last, if at all.
5. **Free S/M items, as fillers:** RP2350 TRNG (S), Xh3irq (S-M), PMU (M), the PCIe
   endpoint-AER QEMU case (S).
6. **No build, any time:** the adversarial reviews (PCIe first, then the BCM GPIO and
   buses).

Waiting on someone else:

- **SPI NOR (L):** phase 12's flash-contract decision (GAP-7), or a provisional interface
  the lead accepts.
- **The owner's call:** raw OTP (recommend moving to phase 15 or closing); DWC2 device
  mode (recommend its own item with a decision record: it needs a device-side USB stack);
  isochronous (no composition needs it); SMMUv3 (named by "DMA-domain attachment", deferred
  by decision 0090); the PMU item's "`time` source" wording (a cycle count is not a
  `time::clock`).

Most at risk, because the model and the driver would encode the same unverified reading
of an undocumented block, with no QEMU peer:

1. **RP1 DMA controller:** DW_axi_dmac's databook is not public; Linux uses a hybrid of
   the legacy channel-enable map and the CFG2 channel config, and the version is 1.01a in
   the tree but 1.02a-lp02 in the datasheet.
2. **DWC2 split transactions:** no databook, QEMU ignores HCSPLT and its hub is full
   speed, so the evidence is model-only until phase 15.
3. **BCM PCM/I²S:** the FIFO depth is inferred, polling underruns in a third of a
   millisecond, and continuous DMA streaming is new work in `dma.hpp`; QEMU maps the
   block as unimplemented.

Corrections this research found in existing text (for the lead; not changed here):

- Decision 0070 item 7 says QEMU's raspi3b runs the bus at full speed. QEMU's DWC2 root
  port takes high speed (`hw/usb/hcd-dwc2.c:1356-1359`); only its `usb-hub` is full speed
  (`hw/usb/dev-hub.c:127`).
- The phase file's BCM bus item says none of the blocks is modelled in QEMU 8.2; QEMU 9 and
  later model SPI0 (`hw/ssi/bcm2835_spi.c`), which gives `spi0.hpp` a raspi3b run.
- The PCIe item's "QEMU's endpoints cannot send error messages" looks wrong: e1000e, igb
  and virtio-pci with `aer=on` carry AER (`hw/net/e1000e.c:478`), and
  `pcie_aer_inject_error` targets them (`hw/pci/pcie_aer.c:639`). One QEMU run confirms.
- Decision 0090 names "the Pi 5's" IOMMU beside QEMU's SMMUv3; by Linux's device tree the
  BCM2712's IOMMU is a Broadcom block (`brcm,bcm2712-iommu`), not an SMMUv3 (a lead).

## SD and SDIO

Sources, cited below by tag:

- **[2835]** BCM2835 ARM Peripherals (06 Feb 2012),
  datasheets.raspberrypi.com/bcm2835/bcm2835-peripherals.pdf: ch. 5 "External Mass Media
  Controller" (pp. 65-90), §4.2.1.3 DREQ table (p. 61), §6.2 alternate functions.
- **[HC2]** SD Host Controller Simplified Specification **2.00** (2007), the only revision
  fetched (4.20 sits behind a challenge that refuses automated clients): §1.13.3 to
  §1.13.5 (ADMA2), §2.2.1 (SDMA System Address, 000h), §2.2.2 (Block Size, 004h), §2.2.10
  (Host Control, 028h), §2.2.30 (ADMA Error Status, 054h), §2.2.31 (ADMA System Address,
  058h). 4.10 added the version 4 registers; read 4.20 by hand before relying on any
  version 4 detail.
- **[PHY6]** SD Physical Layer Simplified Specification **6.00** (the tree cites 9.10,
  decision 0080; these section numbers are the same there as far as `libraries/storage/sd`
  shows): §4.2.4 (signal voltage switch, Table 4-2 S18R/S18A), §4.2.4.5 (tuning, CMD19),
  §4.3.10 (CMD6, Tables 4-13 to 4-17).
- **[SDIO3]** SDIO Simplified Specification **3.00**: §3.2 and §3.3 (CMD5, R4), §5.1 to
  §5.3 (CMD52, R5, CMD53), §6.9 (CCCR, Table 6-1), §6.10 (FBR), §6.11 and ch. 16 (CIS), §8
  (interrupts), §12 (high speed).
- **[Q]** QEMU 11.1.4: `hw/sd/bcm2835_sdhost.c`, `hw/sd/sdhci.c`, `hw/sd/sdhci-internal.h`,
  `hw/sd/sdhci-pci.c`, `hw/sd/sd.c`, `hw/gpio/bcm2835_gpio.c`,
  `hw/arm/bcm2835_peripherals.c`.
- **[LX]** Linux `drivers/mmc/host/bcm2835.c` (kernel.org master), behavioural reference
  only.

What every item here shares:

- `hal/sdhci` is PIO only (`sdhci.hpp`: 566 lines, 538 non-blank). A worker adding DMA or
  timing code first moves the template bodies into `detail/`, as a pure move: the
  400-line `header-bodies` lint is close.
- `sd::host_controller` (`libraries/storage/sd/include/vtr/sd/sd.hpp:226`) has only
  `submit`, `poll`, `card_present`, `set_clock` and `set_bus_width`. Timing modes, SDIO's
  R4 and R5 responses and card interrupts all change that concept, `sd::testing::sim_host`
  and both controllers: one worker at a time.
- The register model to mirror is `vtr/sdhci/testing/sim_sdhci.hpp`: a
  `regs::sim_space<20>` of 32-bit words with an `sd::testing::sim_card` in its slot. Side
  effects happen on the Command write and on `step()`. Every rule the driver breaks is
  pushed to `violations` (a command while inhibited, a data-port access without
  buffer-ready, a narrow access, a response type that does not fit the command). Fault
  knobs are fields: `reset_sticks`, `clock_never_stable`, `inhibit_sticks`,
  `end_transfer_after`.

### SDHOST, the BCM2835's other SD controller

**State.** Built 2026-12-23, without DMA (`hal/bcm2835`'s `sdhost.hpp`; its README has what
each source says). `platforms/aarch64-kernel/include/vtr/platform/board.hpp:239`
already finds the node (`brcm,bcm2835-sdhost`, `platforms/aarch64-kernel/dts/raspi3b.dts:195`,
`reg = <0x7e202000 0x100>`); nothing uses it.

**Sources.** [2835] has no SDHOST chapter; its only fact is DREQ 13 = "SD HOST" (§4.2.1.3,
p. 61). The register map comes from [Q] (`bcm2835_sdhost.c:29-102`) and [LX]
(`bcm2835.c:55-141`), which agree on every offset and bit below. With no primary
document, the model and the driver encode a reading of QEMU and Linux; hardware checks it
in phase 15.

**Hardware facts.** On the Pi 3B and Zero 2 W, the Linux trees put the card on SDHOST (GPIO
48-53, ALT0) and the Arasan on GPIO 34-39 (ALT3) for the CYW43438's SDIO. vtr's
compositions route 48-53 to the Arasan instead (the ALT3 group): both work on silicon.

**Register map** (32-bit only; offsets from 0x7e202000):

| Off | Name | Access | Bits used |
|---|---|---|---|
| 0x00 | SDCMD | RW | [15] NEW (set to start; cleared by hardware when done), [14] FAIL, [11] BUSYWAIT (R1b), [10] NO_RESPONSE, [9] LONG_RESPONSE (R2), [7] WRITE, [6] READ, [5:0] index |
| 0x04 | SDARG | RW | argument |
| 0x08 | SDTOUT | RW | data timeout in card clocks ([LX] resets it to 0xf00000) |
| 0x0c | SDCDIV | RW | [10:0]: f = core_clk / (SDCDIV + 2) ([LX] `bcm2835.c:1108`); in data mode only the low 3 bits apply unless SDHCFG.SLOW_CARD, so [LX] always sets SLOW_CARD |
| 0x10-0x1c | SDRSP0-3 | RO | response; R2 in [127:0] order |
| 0x20 | SDHSTS | W1C | [10] BUSY_IRPT, [9] BLOCK_IRPT, [8] SDIO_IRPT (also the data interrupt), [7] REW_TIME_OUT, [6] CMD_TIME_OUT, [5] CRC16, [4] CRC7, [3] FIFO_ERROR, [0] DATA_FLAG; clear-all 0x7f8 |
| 0x30 | SDVDD | RW | [0] power |
| 0x34 | SDEDM | RW | [3:0] FSM state (0 ident, 1 data, 2 readdata, 3 writedata, 4 readwait, 5 readcrc, ... 0xf start power-down), [8:4] FIFO level, [13:9] write threshold, [18:14] read threshold |
| 0x38 | SDHCFG | RW | [10] BUSY_IRPT_EN, [8] BLOCK_IRPT_EN, [5] SDIO_IRPT_EN, [4] DATA_IRPT_EN, [3] SLOW_CARD, [2] WIDE_EXT_BUS (4-bit), [1] WIDE_INT_BUS, [0] REL_CMD_LINE |
| 0x3c | SDHBCT | RW | bytes per block |
| 0x40 | SDDATA | RW | 16-word FIFO |
| 0x50 | SDHBLC | RW | block count |

**Sequences** ([LX], behaviour only):

- **Reset:** SDVDD=0, SDCMD=0, SDARG=0, SDTOUT=0xf00000, SDCDIV=0, SDHSTS=0x7f8, SDHCFG=0,
  SDHBCT=0, SDHBLC=0; the FIFO thresholds set to 4 ("silicon bug", `bcm2835.c:258`); 20 ms,
  SDVDD=1, 20 ms.
- **Command:** wait for NEW to clear (bounded; [LX] 100 ms), SDARG, then SDCMD with NEW.
  Poll NEW; FAIL or an SDHSTS error bit ends it.
- **Data:** SDHBCT and SDHBLC before the command; words through SDDATA paced by SDEDM's
  FIFO level and FSM state. [LX] fails a transfer whose FSM is not a read or write state
  when the FIFO stalls.
- **DMA** (DREQ 13 through `hal/bcm2835`'s `dma.hpp`): "The block doesn't manage the FIFO
  DREQs properly for multi-block transfers" (`bcm2835.c:466`); [LX] moves the last (read
  threshold - 1) words by PIO. Ship PIO first; DMA as an unticked sub-item.

**Barriers.** PIO needs none (decision 0095 covers DMA rings). DMA through the BCM engine
reuses `dma.hpp`'s control-block cleaning through the domain.

**What QEMU models** ([Q] `bcm2835_sdhost.c`):

- A command completes synchronously on the SDCMD write (`:317-323`): NEW never reads back
  set; BUSY_IRPT is raised at once (`:138-140`).
- SDTOUT and SDCDIV writes are ignored (`:325-328`); no CRC or FIFO_ERROR source; the only
  failure is CMD_TIME_OUT with FAIL when the card does not answer (`:145-148`).
- The FIFO is 16 words; a push when full is dropped silently (`:153-156`).
- IRQ: GPU line 56, INTERRUPT_SDIO (`bcm2835_peripherals.c:434`).
- **The card moves to SDHOST only when GPIO 48-53 FSEL is set to 4 (ALT0)**
  (`hw/gpio/bcm2835_gpio.c:79-101`); FSEL 0 (input) moves it back to the SDHCI. On silicon
  the Arasan group is ALT3, not input, so a driver selecting ALT3 does not move it back on
  QEMU.

The register model adds what QEMU lacks: NEW staying set until `step()` (and the bounded
wait it implies); CRC7, CRC16 and REW timeouts from the `sim_card`'s faults; SDEDM's FIFO
level and FSM with the threshold rule; FIFO overflow and underflow as violations; SDHSTS
W1C, with violations for a command written while NEW is set and SDDATA read with the FIFO
empty. It goes in a new hal/bcm2835/tests/sdhost_model.hpp, in the shape of `bsc_model.hpp` and
`spi0_model.hpp`, with `sd::testing::sim_card` in the slot as `sim_sdhci` has it.

**Builds on.** `libraries/storage/sd` (`sd::host_controller`, `sd::card`), `hal/bcm2835`
(`gpio.hpp`, `pins.hpp`), `regs`. A second `sd::host_controller`:
new hal/bcm2835/sdhost.hpp (BCM-only IP, so not `hal/sdhci`).

**Test plan.**

- Contract: `sd::card`'s block contract suite over the model, SDHC and SDSC.
- Accept, refuse: each SDHSTS error mapped to `sd`'s errors (CMD_TIME_OUT to `timed_out`,
  CRC7/CRC16 to `io_failure`); FAIL without a status bit.
- Late: NEW still set past the bound (reset, `io_failure`); the FIFO stalling mid-block.
- Twice: a second submit while one runs is queued; R1b busy with BUSY_IRPT enabled and
  polled.
- Never: no BUSY_IRPT (the bound fails the request); the card removed (command timeout,
  then reidentify).
- Cancel mid-transfer: FIFO drained, lines reset. Exhaustion: none (no pool).
- QEMU: `rpi_3b_sdhost_qemu`, the `sd_demo` path with the pins at ALT0 and the pattern
  card (`qemu_run.py --sd-pattern`).
- Fuzz: `sdhost_status_fuzz` (SDHSTS, SDEDM and SDCMD read-backs mid-request, as
  `sdhci_status_fuzz` does).

**Size:** M. **Depends on:** nothing; if the speed-mode item changes
`sd::host_controller` first, implement its timing call as legacy and high speed only.

### SDMA and ADMA2 in `hal/sdhci`

**State.** PIO only. `host_stats::other_errors` already counts "ADMA".

**The BCM2835's Arasan has no SDMA or ADMA** ([2835] ch. 5, p. 66):

- Offset 0x00 is ARG2 (ACMD23), not the SDMA address; no 0x54, 0x58 or 0x40 capabilities
  register in the documented map.
- CONTROL0 [4:3] (DMA select) is reserved (p. 73).
- The block's DMA is the system engine's DREQ 11 on the DATA register (p. 66). QEMU's
  raspi3b capabilities are 0x052134b4, SDMA (bit 22) and ADMA2 (bit 19) clear
  (`bcm2835_peripherals.c:24`).

So the item has no Pi 3B target: it is tested on `sdhci-pci` and the register model. The
Pi 4's EMMC2 (ADMA2 in Linux's `sdhci-iproc`) is phase 15 (a lead). **Proposal:** move the
plan's "`sdhci-pci` composition on `q35` or `virt`" from the speed-mode item into this one,
where DMA is testable.

**Register subset** ([HC2] §2.2; 32-bit word access as the driver does now):

| Off | Field | Notes |
|---|---|---|
| 0x00 | SDMA System Address | written before the command; writing it after a DMA Interrupt resumes at the next boundary (§2.2.1) |
| 0x04 [14:12] | SDMA Buffer Boundary | 4 KiB << n (§2.2.2); use 512 KiB or split at pages |
| 0x0c [0] | Transfer Mode DMA Enable | |
| 0x28 [4:3] | DMA Select | 00 SDMA, 01 reserved (ADMA1 in QEMU), 10 ADMA2 32-bit, 11 ADMA2 64-bit (§2.2.10) |
| 0x30 [3] | DMA Interrupt | SDMA boundary, or a descriptor with Int |
| 0x30 [25] | ADMA Error (error bit 9) | |
| 0x40 | Capabilities | [22] SDMA, [19] ADMA2, [28] 64-bit system bus (v3), [27] 64-bit v4 |
| 0x54 [2:0] | ADMA Error Status | [1:0] 00 ST_STOP, 01 ST_FDS, 11 ST_TFR; [2] length mismatch (§2.2.30) |
| 0x58, 0x5c | ADMA System Address | low, high (§2.2.31) |

**The ADMA2 descriptor** ([HC2] §1.13.4): 32-bit form 8 bytes little-endian: [63:32]
address, [31:16] length (0 = 65536), [5:4] Act (00 nop, 01 reserved = nop, 10 tran, 11
link), [2] Int, [1] End, [0] Valid; the 64-bit form is 12 bytes with the address in
[95:32]. Data and descriptor addresses aligned to 4 (32-bit) or 8 (64-bit) bytes
(§1.13.3); the total must be block size × count when Block Count Enable is set. Valid=0
raises an ADMA error at ST_FDS with the address register at the bad line; at ST_TFR or
ST_STOP it points at the next line (§1.13.5).

Version 4 (Host Version 4 Enable, 64-bit addressing, 26-bit length, 128-bit descriptors,
SDMA through 0x58) is out of scope: QEMU implements only the VERSION4 bit
(`sdhci.c:1364-1373`). The README's "Not supported" says so.

**Where sources disagree.** [Q] masks a 32-bit descriptor's data address to `~3`
(`sdhci.c:752`) where the spec makes alignment the driver's duty, and does not check the
64-bit form's alignment. [Q] runs SDMA whatever capability bit 22 says (`:961`) but checks
the capability for ADMA2. [Q] honours Int by pausing until the IRQ is serviced
(`:912-921`), and walks 5 descriptors per 100 ns tick (`SDHC_ADMA_DESCS_PER_DELAY`), so a
long table completes over several ticks.

**Ordering and coherency** (decision 0095, `hal/barrier`):

- Write to the card: map the lease `to_device`, `dma_wmb()`, then the Command write (the
  doorbell that starts SDMA or ADMA).
- The ADMA2 table: written by the CPU, read by the device. Keep it in a lease mapped per
  request through `map(l, to_device)` so a non-coherent domain cleans it: `map_static`
  maintains nothing (`libraries/platform/machine/include/vtr/machine/machine.hpp:91`).
  Then `dma_wmb()` before the Command write. No link descriptor unless a request outgrows
  one table.
- Read from the card: map `from_device`; after Transfer Complete, `dma_rmb()`,
  `unmap(l, from_device)` (invalidates), then set the lease's size.
- SDMA boundary resume: writing 0x00 is a doorbell; for writes `dma_wmb()` first.
- An unaddressable lease (`dma_error`) falls back to PIO for that request, counted.
- The model, under `VTR_BARRIER_TRACE`, records a Command or SDMA-address write with DMA
  enabled and no `dma_wmb` since the last doorbell, as the e1000, NVMe and xHCI models do.

**What QEMU models.** `sdhci-pci` (`sdhci-pci.c`): caps 0x057834b4 by default (SDMA, ADMA1,
ADMA2, high speed, 3.3 V and 1.8 V; no 64-bit bus, so ADMA2-64 needs `capareg=` with bit
28), `sd-spec-version` 2 by default (3 by property), INTx pin A only, the PCI bus's DMA
space. On `virt` with the kernel platform that is `pci_dma()`, identity and coherent
(`platforms/aarch64-kernel/include/vtr/platform/platform.hpp:135`): QEMU never exercises
cache maintenance; the model's non-coherent domain does, as `hal/bcm2835`'s
`dma_model.hpp` does.

**The register model** (`sim_sdhci.hpp`) gains SDMA with the boundary stop and DMA
Interrupt; the ADMA2 walker (nop, tran, link, End, Int, Valid=0, length mismatch) with
ADMA Error Status and the address rules above; reads and writes through a host-memory map
that refuses addresses outside it; violations for a misaligned descriptor or data address,
a table total other than blocks × size, and a DMA Select the capabilities do not offer. It
runs with `machine::linear_dma_domain` over a cache model: reuse
`vtr/bcm2835/testing/coherence_model.hpp`'s or lift it into `regs` or `machine` testing (a
copy needs a "mirrored in" note).

**Builds on.** `regs`, `machine` (`dma_domain`), `barrier`, `pci` (the composition), `sd`.
It implements `sd::host_controller` unchanged; DMA is a `host<B, Domain>` parameter whose
PIO-only default adds nothing (`sdhci_footprint` shows it).

**Test plan.**

- Accept: SDMA single and multi-block, across a boundary, with resume; ADMA2 32- and
  64-bit, tables with nop and link.
- Refuse: Valid=0 (ADMA error, `io_failure`, counted, lines reset); a length mismatch; an
  unaddressable lease falling back to PIO.
- Late: DMA Interrupt after Transfer Complete is ignored ([HC2] §2.2.2).
- Twice: two DMA Interrupts at one boundary.
- Never: no Transfer Complete (the inhibit bound); cancel mid-DMA keeps the lease mapped
  until the lines are reset, then unmaps.
- Exhaustion: a domain with no mapping left (`dma_error::exhausted`).
- Coherency: the non-coherent model catches a dirty destination line; a domain that
  maintains nothing is caught.
- QEMU: `kernel_sdhci_pci_virt_qemu` (block contract reads and writes by ADMA2 and SDMA,
  `-device sdhci-pci,sd-spec-version=3 -device sd-card,drive=...`). `q35` is costlier: the
  UEFI platforms keep firmware's PCI assignment.
- Fuzz: extend `sdhci_status_fuzz` with ADMA Error Status, the ADMA address and DMA
  Interrupt bits mid-request. Bench: a DMA row in `sdhci_bench`.

**Size:** M (L with the `virt` composition, its registry entries and footprint gate).
**Depends on:** nothing (PCIe on `virt` has landed). Split `sdhci.hpp` first.

### SD speed modes (CMD6, high speed, UHS on a model)

**State.** Default speed only: `sd::card` caps the clock at the CSD's TRAN_SPEED (at most
25 MHz); neither `sd` nor `sdhci` sends CMD6.

**CMD6** ([PHY6] §4.3.10): valid in `tran` only; R1 plus a 64-byte status block on DAT (a
single-block read, 100 ms timeout). Mode 0 (arg [31]=0) checks, mode 1 sets. Function
groups are nibbles [3:0] (group 1, access mode: 0 SDR12/default, 1 SDR25/high speed, 2
SDR50, 3 SDR104, 4 DDR50) through [23:20]; 0xF is "no change". Status block, big-endian
bits (Table 4-13): [511:496] max current; [415:400] group 1 support mask (bytes 12-13);
[379:376] group 1 result (low nibble of byte 16), 0xF meaning error or unsupported (Tables
4-15 to 4-17); [375:368] data structure version (byte 17); with version 1, [287:272] group
1 busy status. The switch takes effect within 8 clocks of the status end bit, and only
then may the host raise the clock (§4.3.10.1). The card must be 1.10 or later (SCR
SD_SPEC) with CSD CCC bit 10.

High speed sets Host Control 1 [2] High Speed Enable ([HC2] §2.2.10, gated by capability
bit 21) and at most 50 MHz; on the BCM2835 it is CONTROL0 [2] HCTL_HS_EN ([2835] p. 73).

**UHS** ([PHY6] §4.2.4): ACMD41 with S18R (arg bit 24); the card answers S18A (OCR bit 24,
valid with busy=1). Then CMD11: the host stops SDCLK, checks DAT[3:0] low, sets HC2 [3]
1.8V Signal Enable, waits 5 ms, restarts the clock, checks DAT[3:0] high. CMD6 then
selects SDR50/SDR104/DDR50 and HC2 [2:0] UHS Mode Select. SDR104 (and SDR50 when caps bit
45 says so) needs tuning: HC2 [6] Execute Tuning plus CMD19, at most 40 times within
150 ms (§4.2.4.5); the result is HC2 [7] Sampling Clock Select. The Pi 3B slot has a fixed
3.3 V supply (unverified), so UHS on Pi silicon is a Pi 4 question (phase 15).

**What QEMU models** ([Q] `sd.c`):

- CMD6 is implemented (`:1462-1489`, `:1752-1768`); group 1 support 0x8003 (default and
  high speed), group 2 0x8043.
- **Deviation:** QEMU switches to and reports any function requested, unsupported ones
  included; it never answers 0xF and reports data structure version 0. The driver checks
  mode 0's support mask before mode 1; only the model can test a refusal.
- TRAN_SPEED stays 0x32 (25 MHz) after the switch (`:604`); the spec does not require the
  CSD to change, so the driver takes 50 MHz from the switch.
- No S18A ever (the OCR is the VDD window only, `:420-430`), and CMD11 is
  `sd_cmd_optional`, i.e. illegal (`:2994`): **UHS cannot run on QEMU**. `sdhci`'s `uhs`
  property only lets HC2 bit 3 switch the voltage (`sdhci.c:1376-1382`), and Execute
  Tuning completes at once (`:445-453`).

So high speed runs on QEMU (raspi3b's and sdhci-pci's caps have bit 21) and UHS on the
model only.

**The model** (`sd::testing::sim_card` plus `sim_sdhci`) adds the CMD6 status block with a
support mask, 0xF refusal and busy status; the switch taking effect only after the status,
and a clock above 25 MHz before it as a violation; S18R/S18A, CMD11 with the DAT-level
checks and the 5 ms; CMD19 tuning that passes after N tries or never, with the 40-try,
150 ms bound. `sim_card`'s `command` function is listed at 165 lines in
`tools/size/exceptions.json:48`: new commands get their own functions.

**Builds on.** `sd` (the CMD6 parser and mode choice), `sdhci` (timing). **It changes the
concept:** `set_timing(sd::timing)` (`legacy`, `high_speed`, `sdr50`, ...) in
`sd::host_controller`, with a voltage switch and tuning for UHS; `sim_host` and every
controller implement it (SDHOST as legacy and high speed only).

**Test plan.**

- Accept: high speed, the clock raised only after the switch.
- Refuse: the card answers 0xF; the support mask lacks it; SCR below 1.10; a CRC error on
  the status block (the spec's "the host should issue a power cycle": map to reidentify).
- Late: the status block times out (100 ms).
- Twice: the switch repeated after reidentify (the mode restored after a card change).
- Never: tuning never passes (fall back to SDR25); S18A=1 but no CMD11 response
  (power-cycle at 3.3 V).
- QEMU: raspi3b and sdhci-pci at high speed (`rpi_3b_sd_qemu` checks the mode).
- Fuzz: the 64-byte switch status into `sd_response_fuzz` (card input).

**Size:** M for high speed; L with UHS (propose UHS as its own sub-item). **Depends on:**
the SDMA/ADMA2 item if it adds the `sdhci-pci` composition; never in parallel with
another SD item.

### SDIO bus and function protocol

**State.** Not built: `sd` says "not an SDIO driver", `sdhci` "not SDIO interrupts".

**Protocol** ([SDIO3]):

- **CMD5 IO_SEND_OP_COND**, R4 (§3.2, §3.3): [31] C (ready), [30:28] number of functions,
  [27] memory present, [24] S18A, [23:0] I/O OCR; no CRC, like R3. An I/O-aware host sends
  CMD5 before ACMD41 (§3.1.2); a combo card does both.
- **CMD52 IO_RW_DIRECT** (§5.1): [31] R/W, [30:28] function, [27] RAW, [25:9] 17-bit
  address, [7:0] data.
- **R5** (§5.2.1): [15:8] flags: [7] COM_CRC_ERROR, [6] ILLEGAL_COMMAND, [5:4]
  IO_CURRENT_STATE (00 DIS, 01 CMD, 10 TRN), [3] ERROR, [1] FUNCTION_NUMBER, [0]
  OUT_OF_RANGE; [7:0] data.
- **CMD53 IO_RW_EXTENDED** (§5.3): [31] R/W, [30:28] function, [27] block mode, [26] OP
  code (1 = incrementing), [25:9] address, [8:0] count (0 = 512 bytes in byte mode, or
  infinite in block mode, ended by CMD52 to I/O Abort).
- **CCCR** (§6.9, Table 6-1, function 0 at 0x00-0xFF): 0x00 CCCR/SDIO revision, 0x01 SD
  revision; 0x02 I/O Enable, 0x03 I/O Ready, 0x04 Int Enable ([0] IENM master), 0x05 Int
  Pending, 0x06 I/O Abort ([2:0] AS, [3] RES), 0x07 Bus Interface Control ([1:0] width,
  [7] CD disable); 0x08 Card Capability ([0] SDC, [1] SMB, [6] LSC, [7] 4BLS), 0x09-0x0B
  Common CIS pointer; 0x0C-0x0F suspend/resume, 0x10-0x11 FN0 block size, 0x12 Power
  Control; 0x13 Bus Speed Select ([0] SHS, [3:1] BSS), 0x14 UHS-I support, 0x15 driver
  strength, 0x16 Interrupt Extension.
- **FBR** (§6.10) at 0x100·n: n00h interface code and CSA bits, n09h-n0Bh the function's
  CIS pointer, n10h-n11h block size.
- **CIS** (§6.11, ch. 16): a tuple chain of code, link, body: CISTPL_NULL 00h, MANFID 20h,
  FUNCID 21h, FUNCE 22h (function 0: extension 00h, fn0 block size and max speed; function
  n: 01h), SDIO_STD 91h, SDIO_EXT 92h, END FFh.
- **Interrupts** (§8): on DAT[1] in 4-bit mode, only in the interrupt period. On SDHCI they
  are Normal Interrupt Status [8] Card Interrupt, which the driver masks while servicing
  and unmasks after clearing the function's source.
- **High speed** (§12): CCCR 0x13 SHS/EHS, not CMD6.

**What QEMU models.** None of it: CMD5, CMD52 and CMD53 are `sd_cmd_optional` in `sd.c`
(`:2987, :3024-3025`), answered as illegal. A simulated SDIO function is the only peer
before hardware; the hardware target is the CYW43438 on the Pi 3B and Zero 2 W's Arasan
(GPIO 34-39, ALT3), phase 15. No WLAN driver in this item.

**The model** `sd::testing::sim_sdio` (beside `sim_card`): CMD5 with a power-up delay, RCA
by CMD3; a CCCR and FBR byte map with read-only enforcement, RAW, and
FUNCTION_NUMBER/OUT_OF_RANGE errors; CIS chains in function memory, malformable; one
function with a FIFO register window (byte and block mode, fixed or incrementing), I/O
Ready delayed N polls, an interrupt source; violations for CMD53 block mode without SMB, a
block size above the FBR's, an access to a function not enabled. `sim_sdhci` must accept
block sizes other than 512 for an SDIO card (byte mode is 1 to 512) and model Card
Interrupt.

**Builds on.** `sd` (`host_controller`, `request`; R4 is 48-bit with no CRC and no index
check like R3, R5 is like R1), plus card interrupts in the concept
(`enable_card_interrupt`, a callback from `poll()`). New component
new libraries/storage/sdio (portable): `sdio::bus` (init, CCCR, enable a function, CIS walk)
and `sdio::function` (CMD52 byte, CMD53 block or byte transfer with a lease, the interrupt
awaitable). A class driver (WLAN) comes later, against `sdio::function`.

**Test plan.**

- Accept: an I/O-only card and a combo card; functions 1..7 enabled; block size set and
  read back; CMD53 byte and block with both OP codes.
- Refuse: each R5 flag mapped; R4 never ready (bounded: [SDIO3] §3.1.2 retries CMD5 for
  1 s); a function never setting I/O Ready (bounded).
- Late: an interrupt arriving while masked, served after unmask.
- Twice: interrupts pending on two functions; CMD52 during a CMD53 (§6.6).
- Never: an infinite-count transfer ended by I/O Abort; a card removed.
- Exhaustion: one request at a time, a second gets `no_buffer_space` (as `sd`).
- Malformed CIS: a link past the end, a loop, a missing END, oversize tuples; the walk
  bounded at the 17-bit space and a tuple count.
- Fuzz: `sdio_cis_fuzz` (CIS chains, CCCR images, R4/R5 words). QEMU: none possible (the
  README and Verification say so).

**Size:** L (a new library, concept changes in `sd` and `sdhci`, a model). **Depends on:**
the speed-mode item's concept change; last in the SD group.

### The Pi 3B web image's SD card after boot (carried from 13b)

**State.** `examples/web-app/rpi_sd.hpp`'s `sd_reader::read_at_boot` reads 8 blocks once
(`examples/web-app/rpi.cpp:276-280`). `sd::card` already reidentifies a changed card on its
next request (`card_stats::reidentified`); `sdhci` runs with `card_detect_broken` on the
BCM2835, so a removal shows only as a command timeout.

**Work.** A poll on a timer (a status or 1-block read every N seconds, suspending on
failure as well: CLAUDE.md, "Failures are not timeouts"), so a change is found without a
client request; a route serving a block range (`/sd?lba=&count=`) with a lease from the
connection pool, bounded by `sd`'s 128-block limit.

**QEMU.** `qemu_run.py --monitor` with `eject` and `change` of `sd0` swaps the card ([Q]
`sdhci.c:246-256`: insert and remove raise interrupts after 1 s, which the BCM path
ignores).

**Test plan.** The twin (`examples/web-app/sim/board_rpi.hpp`) with `sim_card` removal and
reinsertion: a served read before the change, a timeout during it, a reidentify, a served
read of the new card's pattern. QEMU: the same with two pattern images.

**Size:** S-M. **Depends on:** nothing; `examples/web-app` only, so it can run beside the
`hal/sdhci` items (mind P13BS-13's twin changes).

## USB (DWC2, hub, classes, xHCI's remainder)

Sources:

- **[USB2]** USB 2.0 (usb.org bundle `usb_20_20250603.zip`, `usb_20.pdf`): 8.4.2 (split
  special tokens), 5.12 (isochronous), 11.12.1 to 11.12.6 (hub controller; 11.12.4 the
  status change bitmap, figure 11-22), 11.14 to 11.22 (transaction translator: 11.17
  bulk/control, 11.18 periodic and 11.18.4 the host's split scheduling, 11.20 interrupt,
  11.21 isochronous, 11.22 TT errors), 11.23 (descriptors), 11.24.2 (class requests:
  .3 Clear_TT_Buffer, .7 Get Port Status with tables 11-21 and 11-22, .9 Reset_TT, .13 Set
  Port Feature).
- **[DWC2]** The Synopsys DWC_otg databook is not public; the BCM2835 manual's USB chapter
  (ch. 15) gives only the base (`0x7E980000`). Register facts come from Linux
  `drivers/usb/dwc2/hw.h` (v6.12, behavioural reference) and QEMU's model; where they
  differ from the silicon, phase 15 decides. Every register is 32-bit, word access.
- **[QEMU]** 11.1.4, `hw/usb/`.
- **[xHCI]** xHCI 1.2 (May 2019). **[HID]** HID 1.11: 7.2.4 Set_Idle, 7.2.6 Set_Protocol,
  appendix B.1. **[BOT]** MSC Bulk-Only Transport 1.0: 3.1, 3.2, 5.1 CBW, 5.2 CSW, 5.3.4
  reset recovery, 6.2/6.3, 6.5, 6.7 the thirteen cases. **[NCM]** CDC NCM 1.0
  (`NCM10_012011.zip`, the 2010-11-24 tracked revision): 3.2.1 NTH16, 3.3.1 NDP16, 3.3.3,
  3.3.4 alignment, 3.4, 3.7, 5.2.1, 6.2.1 GetNtbParameters, 6.2.5 SetNtbFormat, 6.2.7
  SetNtbInputSize, 6.3 notifications, 7.2.

Decision 0070 item 7 says QEMU's raspi3b runs the bus at full speed. The DWC2 root port
takes low, full and high speed (`hcd-dwc2.c:1356-1359`; `dwc2_attach` at 412-452 sets
HPRT0.SPD from the device); it is `usb-hub` that is full speed only (`dev-hub.c:127`
bcdUSB 0x0110, only a full-speed descriptor at 152, ports LS|FS at 617). So on QEMU a hub
never needs split transactions, and nothing on QEMU exercises them.

### DWC2 split transactions

- **State.** Not built. `hal/dwc2` writes HCSPLT as 0 at every channel start
  (`dwc2.hpp:619`); `usb::hub_device` refuses a full- or low-speed device behind a
  high-speed hub with `unsupported` unless the controller has `translates_transactions`
  (`hub.hpp:18-23`, decision 0070 item 7). The Pi 3B's LAN9514 hub is high speed, so on
  the board only high-speed functions work behind it.
- **Sources.** [USB2] 8.4.2, 11.14 to 11.18, 11.20; 11.24.2.3 Clear_TT_Buffer after a
  bulk/control split error (11.17.5); 11.23.1 (bDeviceProtocol 1 single TT, 2 multi TT),
  wHubCharacteristics bits 6:5 TT think time (11.23.2.1). [DWC2] Linux `hw.h` HCSPLT and
  HCINT bits; `hcd_intr.c` split state handling and `hcd_queue.c` microframe scheduler as
  behavioural references.
- **Registers** (channel n at `0x500 + 0x20 n`):
  - HCSPLTn `0x504`: SPLTENA 31, COMPSPLT 16, XACTPOS 15:14 (0 mid, 1 end, 2 begin, 3
    all), HUBADDR 13:7, PRTADDR 6:0 (1-based).
  - HCINTn `0x508`, W1C: ACK 5 and NYET 6 are new to the driver (it handles XFERCOMPL 0,
    CHHLTD 1, AHBERR 2, STALL 3, NAK 4, XACTERR 7, BBLERR 8, FRMOVRUN 9, DATATGLERR 10).
  - HCCHARn `0x500`: LSPDDEV 17 for a low-speed device behind the TT; ODDFRM 29 for
    periodic splits. HFNUM `0x408` FRNUM 15:0 (bits 2:0 the microframe).
- **Programming model.** One packet per channel enable while SPLTENA is set (Linux limits
  a split stage to one max-packet; a periodic OUT split carries at most 188 bytes per
  microframe, 11.18). Start split (COMPSPLT 0) → ACK: re-enable with COMPSPLT 1 → NYET:
  reissue CSPLIT (async until data; periodic only inside 11.18.4's window, else the
  transaction is lost: XACTERR) → NAK: start over with a new SSPLIT → STALL or data: done.
  A periodic SSPLIT goes in microframe Y-1 of the budgeted frame and its CSPLITs in Y+1 to
  Y+3 (11.18.4); Linux avoids a periodic SSPLIT in microframe 7. The toggle advances only
  on the CSPLIT that carried data.
- **Ordering and DMA.** No new memory structures. Each re-enable (SSPLIT → CSPLIT) is a
  new doorbell: HCDMA rewritten and a `dma_wmb` before HCCHAR.CHENA, as today (decision
  0095 item 3); the IN buffer is read after the final CSPLIT's halt and a `dma_rmb`. The
  BCM283x's DWC2 is a non-coherent AHB master (bus addresses through the tree's
  dma-ranges); map and unmap stay per stage, not per split.
- **QEMU.** Ignores HCSPLT: stored (`hcd-dwc2.c:964`) and never read by
  `dwc2_handle_packet` (223-404), which delivers each packet straight to the addressed
  device through any hub (`usb_find_device`, 192). QEMU checks only that split-free paths
  still work.
- **Register model** (`vtr/dwc2/testing/sim_dwc2.hpp`, which already records a wrong
  LSPDDEV, 390-392): add a high-speed hub with a TT to `usb::testing` (`sim_host.hpp`'s
  `hub_model` is full speed, 381); route a packet to a FS/LS device behind it only through
  SSPLIT/CSPLIT with the right HUBADDR/PRTADDR; answer SSPLIT with ACK (or NAK when the TT
  buffer is busy), CSPLIT with NYET a scripted number of times, then data; record a FS/LS
  packet without SPLTENA, a CSPLIT without an ACKed SSPLIT, a periodic SSPLIT outside the
  allowed microframes, a toggle out of step.
- **Builds on.** `hal/dwc2` (`usb::host_controller`), `usb::hub_device` (which passes the
  hub's address, port and TT shape to the controller: a new optional route on the pipe, as
  xHCI's slot context takes route string and TT fields). It lifts the `unsupported`
  refusal; it implements nothing new.
- **Test plan.** Accept: control, bulk and interrupt through the TT, FS and LS. Refuse:
  STALL on CSPLIT; a TT that NAKs every SSPLIT (bounded, counted, the deadline ends it).
  Late: NYET n times then data. Twice: a duplicate CSPLIT answer (toggle not advanced
  twice). Never: CSPLIT always NYET (periodic → XACTERR; async → canceled at the deadline,
  the channel halted cleanly). Clear_TT_Buffer after a bulk split error. Exhaustion: every
  channel busy with splits. Fuzz: extend `dwc2_channel_fuzz` with ACK/NYET in HCINT for a
  split channel.
- **Size: L.** Independent of the other USB items; the model's high-speed hub with a TT is
  shared with the hot-plug item: build it once.

### DWC2 isochronous transfers

- **State.** Not built (README "Not supported"); the usb core has no isochronous transfer
  shape.
- **Sources.** [USB2] 5.6 and 5.12 (no retry; no toggle except the high-bandwidth PIDs
  DATA2/1/0/MDATA), 9.6.6 bInterval (2^(bInterval-1)). [DWC2]: HCCHAR.EPTYPE 19:18 = 1, MC
  21:20 (packets per microframe), ODDFRM 29; HPTXSTS `0x410` (periodic request queue space
  22:16), HFNUM `0x408`, HFIR `0x404`; HCINT.FRMOVRUN 9 when the frame passed before the
  channel ran.
- **Programming model.** Enable with ODDFRM equal to the parity of the (micro)frame it
  should run in (one ahead of HFNUM); a late enable gives FRMOVRUN, a lost packet, not a
  retry. No ACK/NAK, no toggle; an IN length is what arrived (short is normal).
- **Ordering and DMA.** The same doorbell rule. Per-packet mapping on the non-coherent Pi
  costs a clean or invalidate per frame: map a ring once and hand slots back with a
  `dma_rmb` (decision 0095, "return").
- **QEMU.** Treats an isochronous channel as any packet (no ODDFRM or frame timing; the
  eptype is only a name at 216). A device: `usb-audio` (full speed, isochronous OUT EP
  0x01, `dev-audio.c:224-229`) with `-audiodev none`. No isochronous IN device except host
  pass-through.
- **Register model.** Add a frame counter (HFNUM advancing per `step()`), FRMOVRUN for a
  channel whose ODDFRM does not match, no retries, and an isochronous
  `usb::testing::function` endpoint counting packets per frame.
- **Builds on.** A core isochronous shape first (packets per interval, per-packet status
  and length), with its own design note; `hal/xhci` has the same gap (decision 0091), so
  one shape serves both.
- **Test plan.** Accept: a steady stream at bInterval 1 for N frames. Late: an enable after
  the frame (FRMOVRUN counted, the stream continues). Never: a device returning nothing
  (zero length per frame). Exhaustion: periodic queue full (HPTXSTS space 0) defers;
  cancellation mid-stream returns every slot. Fuzz: per-packet length and status in
  `dwc2_channel_fuzz`.
- **Size: M** (plus the shared core shape). Low value until a class needs it (audio is the
  only one): after split transactions, or deferred with the owner's approval.

### DWC2 device (gadget) mode for the Zero 2 W's OTG port

- **State.** Nothing: the usb library is not a device-side stack (README line 8);
  `dwc2.hpp` forces host mode (GUSBCFG.FORCEHSTMODE 29).
- **Sources.** [USB2] ch. 9 (the device side of every standard request), 9.1 device states,
  8.5.3. [DWC2] device block: DCFG `0x800` (DEVSPD 1:0, DEVADDR 10:4), DCTL `0x804`
  (SFTDISCON 1), DSTS `0x808` (ENUMSPD 2:1), DIEPMSK `0x810`, DOEPMSK `0x814`, DAINT
  `0x818`, DAINTMSK `0x81C`, DIEPCTLn `0x900 + 0x20 n`, DIEPTSIZn `0x910 + 0x20 n`,
  DIEPDMAn `0x914 + 0x20 n`, DOEPCTLn `0xB00 + 0x20 n`, DOEPTSIZn `0xB10 + 0x20 n` (EP0:
  SUPCNT for back-to-back SETUPs), DOEPDMAn `0xB14 + 0x20 n`, DIEPTXFn `0x104 + 4 (n-1)`;
  GINTSTS USBRST 12, ENUMDONE 13; GUSBCFG FORCEDEVMODE 30; GOTGCTL `0x000` BSESVLD 19.
  Whether the BCM283x core has dedicated transmit FIFOs is in GHWCFG4 (read on silicon).
- **Ordering and DMA.** DxEPDMA then DxEPCTL.EPENA|CNAK with a `dma_wmb` before the enable;
  DxEPINT read, `dma_rmb`, then the buffer. OUT buffers stay armed for as long as the host
  sends nothing: on the non-coherent Pi, invalidate at completion, not only at arming.
- **QEMU.** No device mode: the device registers read 0 and ignore writes
  (`hcd-dwc2.c:1114-1126`, 1151-1162); no raspi board has a host on the other side.
- **Register model.** Must play the host: SETUP to EP0 (GET_DESCRIPTOR, SET_ADDRESS,
  SET_CONFIGURATION), bulk OUT/IN tokens, bus reset and enumeration-done interrupts, VBUS
  (BSESVLD) on and off. No existing model does the host side.
- **Builds on.** A device-side usb stack that does not exist: ch. 9 request handling,
  descriptor tables built at compile time, a function (CDC-ECM or NCM device side) as an
  `io::packet_device`. A new library and a decision record come before any driver.
- **Test plan.** Enumeration by the modelled host; SET_ADDRESS taking effect after the
  status stage; back-to-back SETUPs; a host reset mid-transfer; VBUS loss completing
  everything with an error; armed OUT buffers exhausted (NAK, not drop). Fuzz: SETUP
  packets from the host (device-side untrusted input).
- **Size: L+.** Recommend its own plan item, with the owner's approval; it shares nothing
  with split or isochronous host work.

### P13BU-13: each hub request its own buffer (before hot-plug)

- **State.** `usb::hub_device` shares one buffer: a request made while another is in
  flight fails with `no_buffer_space` (`hub.hpp:13-16`, 274-283), and `hub_path::present`
  treats that refusal as "present" (usb README).
- **Why first.** The status-change read is an interrupt IN pending almost all the time;
  with one shared buffer it would lock out every port request (reset, status, power). Each
  request takes its lease from a small pool the composition sizes (the in-flight
  operation owns its buffer), or the caller passes one.
- **Test plan.** A port poll during a reset: both complete. A pool of zero: refused with
  `no_buffer_space`, the caller suspends (`io::pause_until`), counted. A request canceled
  mid-flight returns its lease only at the controller's completion.
- **Size: S.**

### The hub's status-change endpoint, for hot-plug on any port

- **State.** Not read (`hub.hpp:13`, decision 0070 item 6): changes are polled with
  GET_PORT_STATUS on the watched port only; `cdc::supervisor` recovers one function.
- **Sources.** [USB2] 11.12.1 (the status change endpoint is interrupt IN, EP1), 11.12.3
  (port change processing), 11.12.4 (the bitmap: bit 0 hub change, bit n port n;
  `ceil((ports+1)/8)` bytes), 11.13; 11.24.2.6 Get Hub Status (tables 11-19, 11-20),
  11.24.2.7 (tables 11-21, 11-22), 11.24.2.1 and .2 Clear Hub/Port Feature (each change
  bit cleared by its C_ feature; the bitmap bit stays set until all of a port's change bits
  are clear). The hub NAKs the endpoint when nothing changed.
- **QEMU.** `dev-hub.c`: EP 0x81, wMaxPacketSize `1 + DIV_ROUND_UP(MAX_PORTS, 8)` = 2
  (MAX_PORTS 8, line 37), bInterval 0xff (115-122). `usb_hub_handle_data` (525-566) NAKs
  when no port changed, otherwise returns `ceil((ports+1)/8)` bytes with bit i+1 per
  changed port; bit 0 is never set; a shorter buffer is BABBLE except a 1-byte read
  (536-540). Attach, detach and resets call `usb_wakeup(s->intr)` (223-268, 426). Hot-plug
  is `device_add`/`device_del` through the monitor (`qemu_run.py --monitor --input`, as
  `kernel_xhci_kbd_virt_qemu` types keys, `platforms/aarch64-kernel/CMakeLists.txt`
  244-247). **Over DWC2 the root port's detach asserts** (`dwc2_detach` /
  `dwc2_child_detach` assert `port->index == 0`, 464-483; the usb README records the
  usb-net unplug assertion): run the hot-plug check behind `usb-hub` on xHCI `virt`, and
  on raspi3b only behind a hub port.
- **Register model.** `sim_host.hpp`'s `hub_model` (381-527) gains the EP1 bitmap (NAK when
  clear, a bit per changed port, bit 0 for local power or over-current), and attach and
  detach of a child at run time.
- **Builds on.** P13BU-13; `usb::hub_device`, `hub_path`, `cdc::supervisor`
  (`recovery.hpp`); the controllers' interrupt transfers (on DWC2 an interrupt IN's NAK
  halts the channel and returns `timed_out`, `dwc2.hpp:741-743`, so the hub driver
  re-polls every bInterval with `io::pause_until`, never in a spin). No new ordering.
- **Test plan.** Accept: a connect on another port is seen from the bitmap, and that port
  alone is reset and enumerated; a disconnect tears down only that port's device. Refuse:
  the endpoint STALLs (cleared once, then fall back to polling, counted). Late: a change
  reported a poll later. Twice: the same bit twice before the C_ clear (one enumeration).
  Never: a hub that never reports (the existing poll of the watched port). Malformed: a
  bitmap longer or shorter than expected, a bit beyond bNbrPorts, bit 0 set (Get Hub
  Status read and cleared). Exhaustion: no address left (port disabled, counted). Fuzz:
  the bitmap and wHubStatus/wPortStatus into `usb_descriptor_fuzz` or a new
  `usb_hub_status_fuzz`.
- **Size: M.** Depends on P13BU-13. The usb README's "hot-plug beyond the recovery of the
  one function" line changes with it.

### USB classes: the HID keyboard (what remains), mass storage, NCM

**HID keyboard.** Mostly built: `usb::hid::keyboard` (`hid_keyboard.hpp`), `hid_test` (14
cases), and `kernel_xhci_kbd_virt_qemu` already types `vtr` through the QEMU monitor
(`--monitor --input "\x01csendkey v..."`). What was left on the day of this note, built since
(phase 13f):

- usb-kbd over DWC2 on raspi3b: the demo image with `--device usb-kbd`. QEMU's keyboard is
  full speed, 8-byte EP 0x81, bInterval 0x0a (high speed: 7) (`dev-hid.c:226-258`); NAK
  when no event (668-669); GET_REPORT, SET_PROTOCOL, SET_IDLE at 610, 631, 641.
- P13BS-10: `hid_test.cpp`'s `keyboard_model` (line 27) does not check the toggle after a
  cleared halt; `sim_host.hpp` flips `p.toggle` per packet (713, 731), and the keyboard
  model should refuse a packet that is not DATA0 after CLEAR_FEATURE(ENDPOINT_HALT)
  ([USB2] 9.4.1, 9.4.5), as the LAN95xx model does.
- Size: S. No dependencies.

**Mass storage (usb-storage) under `block`.** Not built: `kernel_xhci_net_virt_qemu`
only enumerates usb-storage.

- **Sources.** [BOT] 5.1 CBW (31 bytes, signature 0x43425355 "USBC", tag, data length,
  flags bit 7 direction, LUN, CB length 1-16), 5.2 CSW (13 bytes, 0x53425355 "USBS", tag
  echo, residue, status 0 passed, 1 failed, 2 phase error), 5.3.4 reset recovery (Bulk-Only
  Mass Storage Reset, then CLEAR_FEATURE(HALT) on both bulk endpoints), 6.3 valid CSW, 6.7
  the thirteen cases. SCSI from SPC-4/SBC-3 (T10 drafts): TEST UNIT READY, INQUIRY,
  REQUEST SENSE, READ CAPACITY(10) and (16), READ(10), WRITE(10), SYNCHRONIZE CACHE(10).
- **QEMU.** `dev-storage.c`: Mass Storage Reset 0xff and Get Max LUN 0xfe (27-28,
  360-364); a bad CBW size or signature is an error (418-424); CSW at 271; STALL on an
  unexpected direction (200, 335, 554); over `scsi-disk`. `usb-uas` (`dev-uas.c`) is the
  only QEMU user of xHCI streams (337 on).
- **Model.** A `usb::testing` BOT function over a `block::memory_device`: thirteen-case
  disagreements, phase error, a CSW with a wrong tag or short length, STALL in the data
  stage, a device that never sends the CSW.
- **Builds on.** The usb core and any `host_controller`; implements `io::block_device`
  (`vtr/io/block.hpp`) and passes `vtr/io/testing/block_contract.hpp` like
  `libraries/storage/sd`. BOT and SCSI responses are untrusted input.
- **Test plan.** Accept: read and write through the block contract. Refuse: CSW failed →
  REQUEST SENSE → error mapped; phase error → reset recovery. Late: CSW after a NAK run
  (the deadline). Twice: a second CSW or a stale tag (dropped, counted). Never: no CSW →
  bounded reset recovery, then the device failed. A residue larger than asked; READ
  CAPACITY of 0 or absurd block sizes: refused. Exhaustion: the block queue full. Fuzz:
  `usb_msc_fuzz` over CSW, INQUIRY, READ CAPACITY and sense data, with seeds.
- **QEMU.** usb-storage with a raw image on xHCI `virt` and raspi3b DWC2, reading back a
  known pattern.
- **Size: M.**

**NCM.** Not built (usb README "Not supported"). QEMU has no NCM device: `dev-network.c`
is CDC-ECM and RNDIS only.

- **Sources.** [NCM]. NTH16: "NCMH" 0x484D434E, wHeaderLength 12, wSequence, wBlockLength,
  wNdpIndex (table 3-1). NDP16: "NCM0"/"NCM1" (with CRC), wLength (at least 16, a multiple
  of 4), wNextNdpIndex, then (wDatagramIndex, wDatagramLength) pairs ended by (0,0) (table
  3-3, 3.7). Alignment: wNdpInDivisor, wNdpInPayloadRemainder, wNdpInAlignment from
  GetNtbParameters (6.2.1, 3.3.4). **Sources disagree:** the 1.0 tracked revision marks
  NDP16's wNextNdpIndex reserved (0), while Linux `cdc_ncm` and devices chain NDPs through
  it; accept a bounded chain on receive, send one NDP.
- **Model.** A `usb::testing` NCM function written from the specification: data interface
  alternate 0 (no endpoints) and 1 (bulk pair), NTB16 parameters, NETWORK_CONNECTION and
  CONNECTION_SPEED_CHANGE notifications (6.3), scripted malformed NTBs.
- **Builds on.** `usb::cdc::ecm_device`'s bring-up, notification and recovery shape
  (`cdc_ecm.hpp`); implements `io::packet_device` and passes the shared packet contract.
  One NTB holds many frames (up to dwNtbInMaxSize): frames handed out as views would break
  ownership, so copy out or slice leases.
- **Test plan.** Accept: ARP/ICMP over the netstack simulator through the model. Refuse:
  SetNtbFormat or SetNtbInputSize STALLed (defaults, or start fails). Late and never:
  notifications missing (taken as up, as ECM). Twice: duplicate NTB sequence numbers
  (counted). Malformed: wBlockLength beyond the transfer, wNdpIndex out of range or
  unaligned, an NDP loop, a datagram outside the NTB, a zero-length datagram. Exhaustion:
  an NTB with more datagrams than the receive ring. Fuzz: `usb_ncm_fuzz` over NTH16/NDP16
  parsing, with seeds.
- **Size: M.** No QEMU peer; a real peer is Linux's `g_ncm` gadget (phase 15).

### xHCI's remaining gaps (decision 0091), briefly

- **Isochronous.** [xHCI] 4.11.2, the Isoch TRB (figure 6-12, tables 6-32 to 6-34: Frame
  ID, SIA), 4.14.2, 5.5.1 MFINDEX. QEMU schedules isochronous TDs by Frame ID or SIA
  (`hcd-xhci.c:1783-1802`); `usb-audio` is the device. Needs the core's isochronous shape
  (shared with DWC2). M.
- **Streams.** [xHCI] 4.12, 6.2.3 MaxPStreams, 6.2.4 stream context array; QEMU allocates
  `2 << max_pstreams` contexts (`hcd-xhci.c:905-910`); only `usb-uas` uses them: after mass
  storage, if at all. M.
- **USB 3 hubs.** [xHCI] 6.2.2 slot context; USB 3.2 ch. 10 (hub descriptor 0x2A,
  SET_HUB_DEPTH, port status). QEMU has no USB 3 hub: register model only. M.
- **Mass storage.** The class driver above serves xHCI and DWC2 alike.

## BCM2835 peripherals (the "BCM2837 on QEMU raspi3b" section)

Shared facts:

- **Manual:** BCM2835 ARM Peripherals (06 Feb 2012). Bus addresses are `0x7Exx_xxxx`; the
  Pi 3 and Zero 2 W ARM physical address is `0x3Fxx_xxxx` (the tree's `ranges`: drivers
  take the tree's translation, never a constant). Interrupt table 7.5 (p113); DREQ table
  4.2.1.3 (p61).
- **Errata:** elinux.org's "BCM2835 datasheet errata" was not read here; the tree's
  headers already cite it for CPRMAN and SPI0. Each worker reads it for its chapter first.
- **QEMU 11.1.4** `hw/arm/bcm2835_peripherals.c`: PCM (`bcm2835-i2s`) is `create_unimp`
  (:523; reads 0, writes logged); **no PWM region at all** (an access to `0x7e20c000`
  decodes to nothing, so a probe faults); OTP (:120, :385-390) stubbed; SPI0 a real model
  (`bcm2835-spi0`, :167, :477-486, IRQ 54). IRQ numbers:
  `include/hw/arm/raspi_platform.h:134-200`.
- **Interrupt binding:** `platform::bind_irq(spec, line)` and `rearm_irq(line)`
  (`platforms/aarch64-kernel/include/vtr/platform/platform.hpp:103-113`): a level line is
  masked when it fires and unmasked by `rearm_irq` once the driver cleared the source.
  Users to copy: `platforms/aarch64-kernel/demo/sd_demo.cpp:120`,
  `platforms/aarch64-kernel/demo/usb_demo.cpp:207`,
  `examples/web-app/rpi.cpp:259`. The handler only raises an `exec::interrupt_source`
  line; completions come from `poll()` (as `libraries/platform/gpio/include/vtr/gpio/edge.hpp` says).
- **Model pattern:** event-driven register models in virtual time, driven by
  `vtr/bcm2835/testing/bus_drive.hpp` (poll until no progress, then advance the model to its
  next event or the driver's bound); `violations` (rules the driver broke) and `faults()`
  (injected misbehaviour), checked at zero (`spi0_model.hpp`, `bsc_model.hpp`,
  `dma_model.hpp`).
- **Ordering (decision 0095):** none of these blocks has a ring; their DMA goes through
  the legacy engine (`dma.hpp`), whose control blocks reach it through the domain's `map`
  (maintenance ending in `dsb sy` on the Pi). A coherent domain has no barrier before
  `CS = ACTIVE` (0095's consequences). The item that adds DMA streaming (PCM) adds a
  `barrier::dma_wmb()` between the control blocks and the CS write, and `dma_model`
  records a start without one under `VTR_BARRIER_TRACE`.

### PCM / I²S (the `i2s` concept)

**State.** Not started. `pins.hpp` has the `pcm` group (18-21, ALT0); `cprman.hpp` has
`clocks::pcm{0x98, 12, 12}`. The concept (`vtr/i2s/i2s.hpp`) and its contract suite
(`vtr/i2s/testing/contract.hpp`) exist.

**Sources.** Manual ch. 8 (p119-138): 8.3 operation (p121), 8.4 polled, interrupt and DMA
(p122-123), 8.5 error handling (p123), 8.8 registers (p125-138). DREQ 2 (TX) and 3 (RX)
(4.2.1.3). IRQ: GPU 55 `pcm_int` (p113; the tree's `<2 23>`). Linux
`sound/soc/bcm/bcm2835-i2s.c`, behavioural reference.

**Registers** (`0x7e203000`, ARM `0x3f203000`; 32-bit):

| Off | Reg | Fields |
|---|---|---|
| 0x00 | CS_A | EN 0, RXON 1, TXON 2, TXCLR 3 (WO, self-clearing), RXCLR 4 (WO), TXTHR 6:5, RXTHR 8:7, DMAEN 9, TXSYNC 13 (RO), RXSYNC 14 (RO), TXERR 15 (W1C), RXERR 16 (W1C), TXW 17, RXR 18, TXD 19, RXD 20, TXE 21, RXF 22 (RO), RXSEX 23, SYNC 24, STBY 25 |
| 0x04 | FIFO_A | one word per channel sample, right-justified; or two 16-bit samples per word packed (FTXP/FRXP), least significant first |
| 0x08 | MODE_A | FSLEN 9:0, FLEN 19:10 (frame FLEN+1 clocks), FSI 20, FSM 21, CLKI 22, CLKM 23, FTXP 24, FRXP 25, PDME 26, PDMN 27, CLK_DIS 28 |
| 0x0c / 0x10 | RXC_A / TXC_A | CH1WEX 31, CH1EN 30, CH1POS 29:20, CH1WID 19:16, CH2WEX 15, CH2EN 14, CH2POS 13:4, CH2WID 3:0; width = WEX*16 + WID + 8, at most 32 |
| 0x14 | DREQ_A | TX_PANIC 30:24 (reset 0x10), RX_PANIC 22:16 (0x30), TX 14:8 (0x30), RX 6:0 (0x20) |
| 0x18 | INTEN_A | TXW 0, RXR 1, TXERR 2, RXERR 3 |
| 0x1c | INTSTC_A | the same bits, W1C |

Access rules (8.3): everything but EN, TXON and RXON is unsynchronised to the PCM clock
and may change only while TXON and RXON are both 0. TXCLR/RXCLR take 2 PCM clocks; SYNC
echoes after 2 PCM clocks and is how to wait (8.4.1). TXON starts at the next frame with
the first FIFO word as channel 1; TXON 0 stops "immediately if possible or else at the end
of the next frame". Underflow plays zeros and latches TXERR; overflow drops new samples and
latches RXERR; the interface keeps running. After an error in a two-channel unpacked frame
the channels can slip (left/right swap); TXSYNC/RXSYNC say whether the FIFO holds whole
frames (8.5).

FIFO depth: the manual gives none; the 7-bit DREQ levels and Linux imply 64 words. The
model and README say it is an inference (phase 15).

The clock: CM_PCMCTL `0x7e101098`, CM_PCMDIV `0x7e10109c`, a GP-style generator (password
`0x5a` in 31:24) through `cprman::set_rate(clocks::pcm, ...)` (MASH 1 for audio rates from
PLLD 500 MHz or the 19.2 MHz oscillator). BCLK = rate × channels × slot bits; FLEN+1 =
channels × slot bits in the controller role.

**Concept fit.** Underrun plays silence and the next write reports `discontinuity`
(TXERR); capture drops frames while no read is queued (RXERR). Controller role: CLKM 0,
FSM 0; target role: CLKM 1, FSM 1, and `timeout` when no clock arrives (SYNC never
echoes). Formats: I²S is CH1POS 1, CH2POS FLEN/2+1 with FSI; left-justified CHnPOS 0; DSP
A/B by FSLEN 1 and position 1 or 0. Stereo above 16 bits is unpacked and must recover the
slip after TXERR: read TXSYNC and write one pad word when it is clear (8.5 method b), or
stop, clear and restart (method a).

**Polling is not enough.** 64 words is 0.33 ms of 48 kHz stereo 32-bit audio. A
production driver streams by DMA: DMAEN, DREQ_A levels, `to_peripheral` on DREQ 2 and
`from_peripheral` on DREQ 3 through `dma.hpp`. `dma_channel` runs one request at a time
with a gap between; back-to-back needs the next control block linked while the current one
runs (NEXTCONBK written before the running block ends; a CB may change until loaded, ch. 4
p39-40) or a ring of control blocks. That new `dma.hpp` work is the item's main risk.

**QEMU.** Unimplemented (registers read 0): model only.

**Model** (`pcm_model.hpp`, in `spi0_model.hpp`'s shape): a frame clock in virtual time
(from a configured rate, or an external clock for the target role that can be withheld);
64-word TX and RX FIFOs with threshold flags, TXERR/RXERR latching, zeros on underflow,
drop on overflow, TXSYNC/RXSYNC from level and frame position; the 2-clock clear and SYNC
echo; a wire log of frames; a loop-back target supplying RX samples; a DREQ out to
`dma_model`. Violations: MODE/RXC/TXC written while TXON or RXON, FIFO written full or
read empty, overlapping channels, a width past 32, TXCLR without waiting for SYNC. Faults:
no clock in the target role, a bit slip, an RX overrun burst. `dma_model.hpp`'s DREQ is a
fixed pace (`dreq_word_ns`, one `fifo_peripheral`); PCM needs a DREQ input driven by the
peripheral model's FIFO level (a callback per PERMAP), a prerequisite.

**Builds on.** `vtr::i2s`, `dma.hpp`, `cprman.hpp`, `pins.hpp`, `op_queue.hpp`; implements
`i2s::controller`.

**Test plan.** The i2s contract suite against the model, polled (small frames, low rate)
and by DMA. Accept: playback and capture back to back, each format, 16-bit packed stereo,
24- and 32-bit unpacked, mono. Refuse: a rate the generator cannot reach within tolerance,
a width past 32, a second `open` (in_use), a malformed buffer (lease unchanged). Late: a
write after the FIFO ran dry (silence, TXERR, `discontinuity`, channels still aligned: the
TXSYNC path with an odd word count). Twice: stop then open again; a cancel ending at a
frame boundary. Never: target role with no clock (timeout); DMA stalled (timeout, channel
reset). Exhaustion: full port queue (`no_buffer_space`); RX overrun with no read queued.
No fuzz (samples are opaque).

**Size:** L (driver M, plus DMA streaming and the DREQ-coupled model). **Order:** after
DMA interrupt completion.

### PWM (the `pwm` concept)

**State.** Not started. `pins.hpp` has `pwm_12_13`, `pwm_18_19`, `pwm_40_41`;
`cprman.hpp` has `clocks::pwm{0xa0, 12, 12}`.

**Sources.** Manual ch. 9 (p138-147): 9.4 modes, 9.5 quick reference (DREQ 5, pins,
clock), 9.6 registers. The manual's interrupt table names `pwa0`/`pwa1` (GPU 45, 46),
which are not this block; the block has **no interrupt**, and Linux's `pwm-bcm2835` uses
none.

**Registers** (`0x7e20c000`, ARM `0x3f20c000`):

| Off | Reg | Fields |
|---|---|---|
| 0x00 | CTL | channel 1 bits 0-7, channel 2 bits 8-15: PWEN 0/8, MODE 1/9, RPTL 2/10, SBIT 3/11, POLA 4/12, USEF 5/13, CLRF1 6 (write 1), MSEN 7/15 |
| 0x04 | STA | FULL1 0, EMPT1 1, WERR1 2, RERR1 3, GAPO1-4 4-7, BERR 8, STA1-4 9-12; errors W1C |
| 0x08 | DMAC | ENAB 31, PANIC 15:8 (7), DREQ 7:0 (7) |
| 0x10 / 0x20 | RNG1 / RNG2 | period in PWM clocks (reset 32) |
| 0x14 / 0x24 | DAT1 / DAT2 | duty |
| 0x18 | FIF1 | 8-word FIFO shared and interleaved between channels with USEF |

MSEN 1 is the mark/space waveform the concept describes (high for DAT of RNG clocks); MSEN
0 spreads the pulses (9.3). Clock: CM_PWMCTL `0x7e1010a0`, CM_PWMDIV `0x7e1010a4`.

**The open question: when RNG and DAT take effect.** The manual does not say whether a
write applies at once or at the end of the running period, and warns (STA.BERR) that
writes to one register faster than the clock-domain synchroniser corrupt it. The concept
needs changes at a period boundary with a completion. Options: (a) USEF 1, RPTL 1, MSEN 1:
each FIFO word is one period's DAT, so a new duty applies when the running word ends and
EMPT1 marks the boundary (RNG still has none); (b) the reading Linux relies on (the next
period), marked for phase 15. The decision record picks one, the model encodes it, and the
README's "Known hazards" lists it. With both channels on the FIFO, words alternate.

**QEMU.** No PWM on raspi3b: model only, and a composition must not touch the block under
QEMU.

**Model** (`pwm_model.hpp`): a counter per channel in virtual time, the output level per
tick (a wire log of edges), RNG/DAT or the next FIFO word loaded at the boundary per the
chosen reading, the 8-word interleaved FIFO with EMPT/FULL/WERR/GAPO, BERR for two writes
within N PWM clocks. Violations: CTL mode bits changed while PWEN; FIFO written full; a
write faster than the synchroniser. Faults: a counter that stops (`timeout`), BERR.

**Builds on.** `vtr::pwm` (`update_slot`: `written()`, `boundary()`, `fail()` from
`poll()`), `cprman.hpp`, `pins.hpp`; implements the channel concept for two channels.

**Test plan.** The pwm contract suite; quantisation at the limits (RNG 1, RNG 2^32-1,
duty = period, 0); apply from disabled (immediate), mid-period (at the boundary), twice
before a boundary (superseded); cancel before and after the boundary; a destroyed awaiter
still applies; polarity; no boundary (timeout); BERR; both channels on the FIFO. No fuzz.

**Size:** M. **Order:** free; the decision on the update reading first.

### GPCLK (GP0 to GP2 as a clock output)

**State.** Mostly there: `cprman::set_rate(clocks::gp0..gp2, source, hz, mash)` and
`stop()`; `kernel_soc_raspi3b_qemu` programs, reprograms and stops GP0. `pins.hpp` has
`gpclk0` (GPIO 4), `gpclk1` (5), `gpclk2` (6), ALT0. Missing: an object that owns a
generator and its pin, and the manual's limits.

**Sources.** Manual 6.3 (p105-108): Table 6-32 (MASH minimum DIVI 1, 2, 3, 5; min, average
and max output), Table 6-33, "~125 MHz at 1.2 V" maximum and "must not be exposed to
frequencies higher than 25 MHz" with MASH (p106), Tables 6-34 and 6-35. CM_GP0CTL
`0x7e101070`/DIV `0x74`, GP1 `0x78`/`0x7c`, GP2 `0x80`/`0x84`
(`include/hw/misc/bcm2835_cprman_internals.h:175-180`).

**Disagreement.** Table 6-32 writes the fraction as DIVF/1024, but DIVF is 12 bits and
`cprman.hpp`, Linux and QEMU divide by 4096. Keep /4096; the README notes the table.

**What to add.** `gpclk.hpp`: `clock_output<B, Bank>` claiming a generator and its pin;
ALT0 routed only after the generator runs (no glitch on the pin); a MASH setting whose
Table 6-32 maximum exceeds 25 MHz, or any output past 125 MHz, refused; on stop the pin
back to input before the generator stops. GPCLK1 and GPCLK2 may belong to the firmware or
the board: take the owned set from the tree (`clocks = <&clocks BCM2835_CLOCK_GP1>` users),
not a constant.

**QEMU.** CPRMAN models the rates (`hw/misc/bcm2835_cprman.c:604-620`); nothing drives a
pin. The QEMU run is the existing GP0 case plus the route; the waveform is model-only.

**Test plan.** Against `clock_models.hpp` and `gpio_model.hpp`: route after run; MASH
limits refused (Table 6-33's 200 MHz/MASH 3 row); stop order; claim twice (in_use); BUSY
never clears (pin not routed). No fuzz. **Size:** S. **Order:** free.

### Raw OTP registers

**State.** Customer rows come through the firmware (GET_CUSTOMER_OTP `0x00030021`);
`revision.hpp` covers board detection. Open: "the raw OTP registers driven".

**What is known.** No Broadcom description is public. Names and offsets (`0x7e20f000`:
BOOTMODE 0x00, CONFIG 0x04, CTRL_LO 0x08, CTRL_HI 0x0c, STATUS 0x10, BITSEL 0x14, DATA
0x18, ADDR 0x1c, WRITE_DATA_READ 0x20, INIT_STATUS 0x24) come from elinux.org's "BCM2835
registers" page, itself derived from leaked headers; QEMU copies them
(`include/hw/nvram/bcm2835_otp.h:21-30`) and leaves every register `LOG_UNIMP`, reading 0
(`hw/nvram/bcm2835_otp.c`: "unimplemented due to lack of documentation"). QEMU's row
layout (66 rows; row 32 bit 6 the program lock; customer rows 36-43; private key 56-63)
is what the firmware's tags expose (`bcm2835_property.c:340-404`), which Raspberry Pi's
`vcmailbox` tools use; the register sequence exists only in reverse-engineered
open-firmware projects, which are not a specification.

**Assessment.** Not doable to the standing quality bar before hardware: no public source
to write a model from, QEMU stubs it, and on the board the VideoCore firmware owns the
block (concurrent ARM access is unsafe). Decision 0092 already keeps raw OTP out "until a
composition needs" it. **Recommendation:** the owner moves this sub-item to phase 15 or
closes it; no worker starts it.

### BCM DMA interrupt completion

**State.** `dma.hpp` is polled (INTEN off); `dma_model.hpp` has no interrupt output.

**Sources.** Manual 4.2.1 (p40-59): CS.INT bit 2 W1C (p49), CS.END bit 1 W1C, TI.INTEN
bit 0 (p52; lite p57), INT_STATUS `0x7e007fe0` (a bit per channel, p59), ENABLE
`0x7e007ff0`. The lines are not in the manual's table (7.5 marks GPU 16-31 "should not be
enabled"); they come from the tree (`brcm,bcm2835-dma`: a specifier per channel,
`interrupt-names` dma0 to dma14 and "dma-shared-all").

**Disagreement on the lines.** QEMU wires channels 0-10 to GPU 16-26 and ORs 11-14 onto GPU
27 (`hw/arm/bcm2835_peripherals.c:30-31, 200-219`), while its own `raspi_platform.h:161-162`
names 27 and 28 `INTERRUPT_DMA11`/`DMA12`; Linux's binding gives 11-14 the shared line.
The driver takes the line from the tree, and a shared line needs a demultiplexer that
reads INT_STATUS (or each CS.INT) and wakes every channel whose bit is set.

**QEMU.** On END with TI.INTEN it sets CS.INT and the INT_STATUS bit and raises the line
(`hw/dma/bcm2835_dma.c:143-148`); writing CS.INT clears all three (:234-237); INT_STATUS is
read-only in QEMU (:292), RW in the manual. The whole chain runs inside the CS write, so
the interrupt is pending before the store returns: QEMU tests the binding and the clear,
not the wait.

**What to build.** INTEN on the last control block of a request only (one wake per
completion); `bind_irq` the channel's specifier; the handler raises the channel's line;
`poll()` clears END and INT (one W1C write), completes, then `rearm_irq`. The deadline
stays (a lost interrupt still ends in `timeout`). The INT clear precedes `rearm_irq` (a
level line re-fires otherwise).

**Model.** CS.INT and INT_STATUS set at END when INTEN, a level output per channel and the
OR of 11-14, W1C on CS.INT. Violations: INTEN on a block other than the last, a rearm
before the clear.

**Test plan.** Completion by interrupt with the poll loop idle until the line rises; a
lost interrupt still times out; a spurious line (no INT bit) wakes nothing, counted; two
channels finishing together on the shared line; cancel with the interrupt pending (no
double completion); ERROR without END completes as a fault. QEMU: `kernel_bus_raspi3b_qemu`'s
copy waits on the line. No fuzz. **Size:** S-M. **Order:** first of this group; PCM needs
it.

### Interrupt wake-up for BSC, SPI0 and AUX SPI; binding the GPIO edges

**State.** The three bus drivers are polled with a per-transaction deadline. The GPIO
bank's edge path is written for an interrupt (`gpio.hpp:30-40`, GPU 49/50), but no
composition binds it.

**Lines.**

- BSC (manual 3.2, p28-37): C.INTR 10, INTT 9, INTD 8; GPU 53 `i2c_int`, shared by BSC0-2.
  QEMU raises it on INTR&RXR, INTT&TXW, INTD&DONE (`hw/i2c/bcm2835_i2c.c:37-50`).
- SPI0 (10.6.2, p158): CS.INTR 10, CS.INTD 9; GPU 54 `spi_int`; QEMU raises it on INTD&DONE
  or INTR&RXR (`hw/ssi/bcm2835_spi.c:37-44`).
- AUX SPI (2.3, p20-27): CNTL1 bit 6 done IRQ, bit 7 TX empty IRQ; AUX_IRQ (`0x7e215000`)
  bits 0 mini UART, 1 SPI1, 2 SPI2; one line, GPU 29, shared with the mini UART. QEMU's
  `bcm2835_aux` has only the UART: AUX SPI wake-up is model-only.
- GPIO: GPU 49-52 `gpio_int[0..3]` (the manual does not say which pins each serves;
  `gpio.hpp` uses 49 and 50 as the two banks, the tree's `<2 17>` `<2 18>`, as Linux
  does). QEMU's GPIO has no interrupts.

**What to build.** Each driver keeps its deadline and gains an optional interrupt binding
(a template flag, as `gpio_bank<B, Edges>`). TXW and RXR are level and continuous: the
driver clears INTT/INTR when it has nothing to write, or the line re-fires forever (a spin
through the interrupt path). Interrupts do not close the BSC's repeated-START window
(README "Known hazards": no interrupt fires at "DLEN 0 and TXE"): say so, do not claim it
fixed. AUX's shared line needs a demultiplexer over AUX_IRQ with the mini UART's owner.

**SPI0 on QEMU 11.** QEMU 9 and later have `bcm2835-spi0` (`hw/ssi/bcm2835_spi.c`):
CS/FIFO/CLK/DLEN/LTOH/DC, 64-byte FIFOs, TXD/RXD/RXR/RXF/DONE, INTD/INTR and the IRQ.
Limits: each FIFO write transfers at once (`flush_tx_fifo`, :88-100); DMAEN and LEN
(LoSSI) are `LOG_UNIMP` (:170-180); the chip selects are not connected, so an attached
`m25p80` is permanently selected (`hw/ssi/ssi.c:89-91`); CPOL, CPHA, CSPOL and the divider
have no effect. It offers a step in `kernel_bus_raspi3b_qemu` like BSC1's: SPI0 routed, a
JEDEC READ ID (0x9f) to an attached flash, DONE and the interrupt on GPU 54 (one command
per boot unless `m25p80` returns to idle after the ID bytes: check first).

**Test plan.** Per driver, against its model with an IRQ output: completion by interrupt
with polling idle; a lost interrupt (the deadline fires); a spurious line; the level
re-fire (INTT left on with an empty queue: the model counts assertions, the test bounds
them); shared lines (three BSCs; SPI1, SPI2 and the mini UART); cancel with the interrupt
pending. QEMU: BSC1 and SPI0 by interrupt on raspi3b. GPIO edges bound in a composition,
tested on the model only. No fuzz. **Size:** M. **Order:** after the DMA interrupt item.

### Items left only with their adversarial review

What each review should aim at (one review can take several blocks; GPIO and the buses
first):

- **GPIO:** the GPEDS W1C race against `deliver()` (an edge between read and clear),
  give-back while a waiter is suspended, run-time index bounds (54 pins, banks of 32),
  GPPUD's 150-cycle waits on a faster core, pins 48-53 (the SD card) claimable.
- **Clocks:** MASH minimum DIVI and the maximum frequency, firmware-owned generators
  reachable through a forged `clock_desc`, BUSY never clearing mid-sequence, PLL arithmetic
  at the widest NDIV, FRAC and prescaler.
- **Thermal:** the coefficients' source (Linux's, not the manual's), VALID never set,
  negative and saturated readings, the sticky-bit clear race in `throttled(clear)`.
- **OTP and revision:** `decode_revision` on old-style and reserved codes, the fuzz
  target's reach, `check_board` when MIDR and the tree disagree.
- **DMA:** cancel racing END, a chain of exactly `max_block_bytes`, the domain map failing
  mid-chain (leases returned?), the coherent path with no barrier, `moved()` against a
  CONBLK_AD outside the chain.
- **Framebuffer:** the firmware's answer (pitch × height against size, a bus address
  outside the window, alignment), release on every refusal, palette bounds.
- **Buses:** the DLEN reading on NACK across a queued repeated START, a stray byte left in
  a FIFO between transactions, abandon with the lease, divider rounding at both ends,
  chip-select idle time.

## Portable buses, measurement and the RP2350

### PCIe enumeration on `virt`: what is left

**State.** Landed (decision 0090): `pci::assign`, `topology<N>`, `pcie.hpp` (link, AER,
bounded secondary bus reset), MSI and MSI-X, `sim_config`, the kernel platform's `pci_*`
services, `pci_test`, `pci_topology_fuzz`, `kernel_pci_virt_qemu`,
`kernel_pci_aer_virt_qemu`. The item is open for its `partial:` lines:

| Gap | Named by the item? | Verdict |
|---|---|---|
| Adversarial review | the rules (every library) | in scope; no build; run first |
| IOMMU (a DMA domain per function) | yes: "DMA-domain attachment" | in scope; 0090 defers it, so the owner decides if it stays out |
| AER from endpoints on QEMU | yes: "error reporting" | in scope, and the stated reason looks wrong (below) |
| Hot plug, ARI, SR-IOV, expansion ROMs | no | deviations recorded in 0090; out unless the owner adds them |
| UEFI platforms reassigning | no | deviation (firmware's assignment is right there) |

**Sources.** PCI Express Base 6.x (PCI-SIG members only): 7.5.3 (Slot registers for hot
plug), 7.8.4 (AER), 7.8.7 (ARI), ch. 9 (SR-IOV); PCI Local Bus 3.0 6.2.5.2 (expansion ROM
BAR 0x30, bridges 0x38). Arm SMMUv3, IHI 0070 (free): 3.3 stream table, 3.5 command queue,
3.6 event queue, 5.2 STE, 5.4 CD, 6.3 registers. QEMU: `hw/arm/smmuv3.c:280-316` (IDR0: S1P
and S2P, AArch64 TTF only, COHACC=1, two-level tables; IDR5: OAS 44 bits, 4K/16K/64K);
`hw/arm/virt.c:2003-2068` (the `/smmuv3@` node and `iommu-map`, `-M virt,iommu=smmuv3`);
`hw/pci/pcie_aer.c:639` (`pcie_aer_inject_error`, HMP `pcie_aer_inject_error <id> ...`);
`hw/net/e1000e.c:478`, `hw/net/igb.c:446-448`, `hw/virtio/virtio-pci.c:2279` (`aer=on`):
endpoints with AER; `hw/net/igb.c:446`, `hw/nvme/ctrl.c:9099,9178`: ARI and SR-IOV;
`hw/pci/pci.c:88` (`romfile`). Linux `drivers/iommu/arm/arm-smmu-v3/`, reference only.

**Sources disagree.** The phase file says "QEMU's endpoints cannot send error messages".
QEMU's e1000e, igb and virtio-pci (`aer=on`) carry AER, and `pcie_aer_inject_error` on one
records the error and sends the message upstream. One run settles it: inject a correctable
error at an e1000e behind a root port and read the root port's Root Error Status.

**SMMUv3 subset (if the IOMMU stays in scope).** Page 0: IDR0-5 (0x00-0x14, RO), CR0 (0x20:
SMMUEN 0, EVENTQEN 2, CMDQEN 3) and CR0ACK (0x24, poll per enable), CR1 (0x28: table and
queue cacheability), CR2 (0x2C), GERROR/GERRORN (0x60/0x64, toggle protocol), STRTAB_BASE
(0x80, 64-bit), STRTAB_BASE_CFG (0x88: LOG2SIZE, FMT, SPLIT), CMDQ_BASE (0x90),
CMDQ_PROD/CONS (0x98/0x9C, index plus wrap), EVENTQ_BASE (0xA0), EVENTQ_PROD/CONS (page 1,
0x100A8/0x100AC). Commands: CMD_CFGI_STE, CMD_CFGI_ALL, CMD_TLBI_NH_ALL / S12_VMALL,
CMD_SYNC. Each queue is a ring: decision 0095 applies in full (STE and CD bodies,
`dma_wmb`, CMDQ_PROD; EVENTQ_PROD, `dma_rmb`, the record, `dma_rmb` before EVENTQ_CONS).
QEMU's SMMU is coherent; a stage 1 walk would use `hal/aarch64`'s `page_tables.hpp`
format.

**What QEMU models.** SMMUv3 stage 1 and 2, two-level stream tables, no stalls, ATS or
PRI; native hot plug on `pcie-root-port` (`device_add`/`device_del`, Slot Status presence
and attention events); ARI and SR-IOV on igb and nvme; ROMs through `romfile`. The model
to extend is `pci::testing::sim_config`; an SMMU model would follow
`vtr/xhci/testing/sim_xhci.hpp` (a ring device whose doorbell checks the barrier count).

**Builds on.** `libraries/platform/pci`, `machine`'s DMA domains, `devicetree`
(`iommu-map`), `hal/barrier`. The IOMMU implements the `machine` DMA-domain concept per
function, in a new hal/arm/smmuv3 (decision 0059's placement of Arm IP).

**Test plan (IOMMU).** Accept: a function's DMA through its domain reaches the mapped page
(virtio-net or NVMe under `iommu=smmuv3`). Refuse: an unmapped IOVA raises a translation
fault event, reported, the function quiesced. Late: a CMD_SYNC past its bound (model) is
an error, not a spin. Twice: a page mapped twice refused; unmap then map reuses only after
the TLBI completes. Never: CR0ACK never following CR0 (model). Exhaustion: a full command
queue waits on CONS through the executor (suspends); an event queue overflow counts lost
events. Fuzz: `smmu_event_fuzz` (event records are device input). AER: one
`kernel_pci_aer_virt_qemu` case injecting at an endpoint.

**Size.** Review S (no build); endpoint AER on QEMU S; SMMUv3 L; hot plug M, ARI and SR-IOV
M, ROMs S, only if the owner adds them. **Order.** The review first; nothing else in 13f
waits on these gaps (the RP1 endpoint layer needs only `sim_config` and `assign`). Decision
0090 names "the Pi 5's" IOMMU beside SMMUv3; the BCM2712's is a Broadcom block by Linux's
tree (`brcm,bcm2712-iommu`), a lead to check before the Pi 5 justifies an SMMUv3 driver.

### SPI NOR flash (JEDEC SFDP) on QEMU's emulated flash

**State.** Nothing in the tree. Phase 12's raw-flash item (now in
`plan/phase-13f-peripheral-drivers.md`, moved at phase 12's close)
names "13f's SPI NOR on QEMU" as one of the flash contract's three implementations and
puts the contract's decision record first (GAP-7).

**Sources.** JESD216 (SFDP, revisions A-F; free with a JEDEC registration, not
redistributable). Public substitutes with the same layout: datasheets that print their
SFDP tables (Macronix MX25L25645G, Winbond W25Q256JV; Winbond W25Q128JV rev I 8.2.28 gives
5Ah: 24-bit address, 8 dummy clocks, a 256-byte SFDP area). Commands from the same
datasheets: 9Fh RDID, 05h RDSR, 06h WREN, 02h PP, 20h/52h/D8h erase, 03h/0Bh read, B7h/E9h
4-byte mode, 66h/99h reset. QEMU: `hw/block/m25p80.c` (parts 218-369; RDSFDP 1574-1580 and
1692; the status register at 1384 has only WEL: WIP never sets), `hw/block/m25p80_sfdp.c`
(tables for n25q256a, mt35xu01g/02g, mx25l25635e/f, mx66l1g45g, w25q80bl/256/512jv/01jvq/
02jvm, is25wp256). Linux `drivers/mtd/spi-nor/sfdp.c`, reference only.

**Where an SPI NOR is reachable on QEMU.** Machines wiring an m25p80 to a controller:
sifive_u (`hw/riscv/sifive_u.c:595-606`: is25wp256 on QSPI0 CS 0, with an SFDP table),
Aspeed (`aspeed_smc`, complex), xilinx-zynq-a9 (n25q128, no SFDP table), npcm7xx/8xx,
msf2-som, sabrelite, xlnx-zcu102. **raspi3b is not usable:** `bcm2835_spi` drives no chip
select, so the flash is never deselected and its commands never end. **The cheapest path is
`qemu-system-riscv32 -M sifive_u`** (in the local 11.1.4 build; the U34 on riscv32,
`include/hw/riscv/sifive_cpu.h:25`; at least two harts, `sifive_u.c:660-663`). Its SPI:
SCKDIV 0x00, SCKMODE 0x04, CSID 0x10, CSDEF 0x14, CSMODE 0x18 (AUTO 0, HOLD 2, OFF 3),
DELAY0/1 0x28/0x2C, FMT 0x40, TXDATA 0x48 (bit 31 FULL), RXDATA 0x4C (bit 31 EMPTY),
TXMARK/RXMARK 0x50/0x54, FCTRL 0x60, FFMT 0x64, IE/IP 0x70/0x74; 8-entry FIFOs
(`hw/ssi/sifive_spi.c:32-60`); the FU540-C000 manual's SPI chapter describes it. QSPI0
0x10040000, UART0 0x10010000, PLIC 0x0C000000, CLINT 0x02000000 (`sifive_u.c:70-91`).
Cost: a SiFive SPI driver implementing `spi::controller` (S-M) and a board variant of the
RV32 platform (M: the SiFive UART or semihosting, the second hart parked, the CLINT where
`virt` has it). The same machine's Cadence GEM (0x10090000) is one `hal/cadence` drives.

**QEMU deviations.** The SiFive SPI drives chip select as `!CSMODE` (`sifive_spi.c:84`):
AUTO deselects, HOLD and OFF select, where the manual's OFF never asserts; use HOLD for a
command and AUTO to end it, and keep the model faithful to the manual. m25p80
(`hw/block/m25p80.c`) takes the RDSFDP address in 3 bytes in 4-byte mode too
(`get_addr_length`), as W25Q128JV 8.2.28 says. It differs from the datasheets where a
driver's mistakes would show, so these are the model's to catch:

- WEL is cleared by a status write, WRDI and a reset, but not by a program or an erase: one
  WREN serves for all later ones, and WEL says nothing about a failure.
- A program that passes the end of its page runs on into the next one, and takes effect
  byte by byte, not when the chip select rises.
- An erase starts at the exact address given, and ignores the block protection.
- WIP never sets.

is25wp256's table (dword 1) says 3-byte addresses only for 32 MiB, and has no 4-byte
instruction table; dword 16 offers dedicated 4-byte opcodes, B7h, and the bank register
17h, which in QEMU only sets the high address byte.

**Table subset.** SFDP header (8 bytes at 0: signature "SFDP" 0x50444653, minor, major,
NPH = headers - 1, access protocol 0xFF), then 8-byte parameter headers (ID LSB, minor,
major, length in dwords, 24-bit pointer, ID MSB). Basic Flash Parameter Table (ID 0xFF00):
dword 1 (4K erase and opcode, address bytes 3, 3-or-4, 4), dword 2 (density: bit 31 clear,
bits + 1; set, 2^N bits), dwords 8-9 (four erase types: 2^N size and opcode), dword 11
(page size 2^N, program and erase times, rev B+), dwords 15-16 (quad enable, 4-byte entry
and exit, soft reset, rev B+). Lengths: 9 dwords at 1.0 (QEMU's n25q256a,
`m25p80_sfdp.c:24-26`), 16 at rev B (QEMU's is25wp256 header is 1.6 with 16 dwords,
`:483-486`), 20 at rev D+; accept each and ignore unknown headers. No DMA.

**Builds on.** `libraries/platform/spi` (a message of up to four segments in one lease:
command, address, dummy, data). It implements phase 12's flash contract once that decision
exists; until then a provisional interface (read, program a page, erase a block,
geometry) in a new libraries/storage/spi-nor, with the hardware-neutral SFDP parser.

**Test plan.** On a NOR model behind `spi`'s simulated controller, written from the
datasheets (WEL and WIP, page wrap within 256 bytes, erase to 0xFF, program only clearing
bits). Accept: geometry from SFDP; read, erase, program, read back. Refuse: no SFDP
signature or a BFPT under 9 dwords (fall back to RDID or refuse); program without WEL (the
model's: see the deviations above). Late: WIP past the erase bound is a timeout
(suspending between polls). Twice: a program over unerased bytes caught by verify; WREN
twice harmless. Never: all 0xFF or 0x00 answers refused at RDID. Exhaustion: the
controller's queue full. Fuzz: `sfdp_fuzz` (header, parameter headers, BFPT of every
revision), seeds read from QEMU's parts over the wire and from datasheet tables. QEMU:
`rv_spi_nor_sifive_u_qemu` reads SFDP, erases, programs and reads back a sector of an
`-drive if=mtd` image and checks the file.

**Size.** L: the library with parser and fuzz (M), the SiFive SPI driver (S-M), the
sifive_u board variant (M). M without the board, but then "on QEMU's emulated flash" is
not met. **Order.** After phase 12's flash-contract decision, or with a provisional
interface the lead accepts. (QEMU's raspi3b SPI0 can still read a flash's JEDEC ID once,
which the BCM bus item can use.)

### PMU cycle and event counting as a measurement source

**State.** Nothing in the tree (no PMU, DWT or `mcycle` use). Benchmarks time with
`std::chrono::steady_clock` (`tools/bench/include/`); `time::clock`
(`libraries/core/time/include/vtr/time/time.hpp:83`) returns nanoseconds; `tick_scale.hpp` converts ticks.

**The item's wording.** A cycle count is not a `time::clock`: the core clock changes with
DVFS on hardware, and QEMU's cycle counter is virtual time × 1 GHz. The item lands a
separate concept (a monotonic 64-bit counter of a named event, with `supported(event)`),
which the measurement tools take beside the clock; its decision record settles it.

**Sources.** Arm ARM DDI 0487, "The Performance Monitors Extension" (D7 up to revision G;
renumbered later: cite the revision used): PMCR_EL0 (E 0, P 1, C 2, D 3, DP 5, LC 6, N
15:11), PMCNTENSET/CLR_EL0 (bit 31 cycles, bit n counter n), PMCCNTR_EL0 (64-bit),
PMCCFILTR_EL0 (P 31, U 30, NSK 29, NSU 28, NSH 27; reset UNKNOWN: write it),
PMEVTYPER<n>_EL0 (evtCount 15:0), PMEVCNTR<n>_EL0 (32-bit before PMUv3p5), PMOVSCLR_EL0,
PMCEID0/1_EL0, PMUSERENR_EL0 (EN 0, SW 1, CR 2, ER 3), ID_AA64DFR0_EL1.PMUVer (11:8; 0
none, 0xF IMPDEF), MDCR_EL2 (HPMN, TPM, TPMCR, HPME: the kernel drops from EL2 to EL1,
`platforms/aarch64-kernel/README.md:10`). Cortex-A53 TRM ch. 12 (6 counters), Cortex-A72
TRM ch. 11. RISC-V privileged 3.1.10-3.1.12 (`mcycle`, `minstret`, `mhpmcounter`,
`mcountinhibit`); RP2350 datasheet 3.8.9 (Hazard3: MCYCLE 0xB00, MINSTRET 0xB02,
MCOUNTINHIBIT 0x320; no HPM events). Armv8-M DWT (DWT_CTRL 0xE0001000, DWT_CYCCNT
0xE0001004, DEMCR.TRCENA). Linux `perf_event_open(2)`.

**Sources disagree.** The RP2350 datasheet's table 149 gives DWT_CTRL.NOCYCCNT reset 1 (no
cycle counter) while the DWT overview lists CYCCNT. Read NOCYCCNT at run time and refuse
when set; phase 15 settles it.

**What QEMU models.** AArch64 PMUv3 on every A-profile CPU vtr uses
(`target/arm/cpu64.c:694-740` A53, PMCR reset 0x41033000, N = 6; `target/arm/tcg/cpu64.c:320` A72; `-cpu
max`). Events (`target/arm/cpregs-pmu.c:137-170`): SW_INCR; CPU_CYCLES as virtual ns ×
`ARM_CPU_FREQ` = 1 GHz (`:16, 76-82`); INST_RETIRED only with `-icount shift=N`
(`:89-100`), otherwise absent from PMCEID0; the STALL events present but always zero. A
cycle count is deterministic only under `-icount`. Overflow interrupt: PPI 23 on `virt`
(`include/hw/arm/bsa.h:27`). RISC-V TCG `mcycle` is the host's TSC
(`target/riscv/tcg/csr.c:1066-1091`), not deterministic. x86 TCG has no counter MSRs.
Cortex-M: no DWT model.

**Implementations (the three-implementation rule).** No-OS: AArch64 PMUv3 in `hal/aarch64`
(`isb` around a read, as `cpu.hpp:36-40` does for CNTVCT; no DMA, so decision 0095 does
not apply); `mcycle`/`minstret` in `hal/riscv` (high, low, high on RV32); DWT where present
in `hal/cortex_m`. Linux: `perf_event_open` in a new `hal/linux` component (counting mode,
`read()`). Simulated: a scripted counter on the simulation's clock, with refusal and wrap
injected.

**Test plan.** Accept: the cycle counter monotonic across a loop, its delta under
`-icount shift=0` within a bound (`kernel_pmu_virt_qemu`, raspi3b too); INST_RETIRED under
`-icount`. Refuse: PMUVer 0 or 0xF, an event absent from PMCEID, perf `EACCES`/`ENOENT`,
DWT NOCYCCNT. Twice: a counter claimed twice refused; release then claim. Never: a counter
that does not advance (QEMU's STALL events read zero: a zero count, documented, not an
error). Wrap: 32-bit event counters extended through the overflow flag, tested near 2^32;
PMCR.LC set for a 64-bit cycle counter. Exhaustion: N+1 counters claimed (N from PMCR.N,
which MDCR_EL2.HPMN limits at EL1, `cpregs-pmu.c:671`). No fuzz.

**Size.** M (three backends, a concept, a decision record, two QEMU runs). **Order.** No
dependencies; the entry code's MDCR_EL2 setting (HPMN = N, no traps) before the drop to
EL1 is the one change outside the new code.

### RP2350 Xh3irq (the Hazard3 external interrupt controller)

**State.** Nothing in the tree. `hal/riscv` drives the PLIC (`plic.hpp`, `hal/riscv/src/plic.cpp`):
`setup`, `enable_line` (completes the claim once the driver serviced its device), and
`detail::claim_all(claim, take)`, a bounded drain tested with lambdas for the claim
register (`hal/riscv/tests/drivers_test.cpp:167-200`); the machine layer installs the external
handler through `set_external_handler` (`riscv.hpp`). Xh3irq takes the same shape.

**Sources.** RP2350 datasheet, release 9: 3.8.6.1 Xh3irq (.1 array CSRs, .2
enable/pending/force, .3 MEINEXT, .4 priority, .5 MEICONTEXT, .6 a minimal handler); 3.8.9
CSR list, tables 427-432; 3.8.8 configuration (NUM_IRQS 52, IRQ_PRIORITY_BITS 4, inputs not
registered); 3.2 IRQ numbers (52; 46-51 are SPAREIRQ_IRQ_0-5, wired to nothing). The
upstream description: github.com/Wren6991/Hazard3, `doc/`. QEMU: no model; on QEMU's RV32
CPUs CSRs 0xBE0-0xBE5 are illegal.

**CSRs** (32-bit, machine mode):

- MEIEA 0xBE0 (enable), MEIPA 0xBE1 (pending, read-only, level), MEIFA 0xBE2 (force):
  array CSRs. Bits 31:16 are a 16-bit window; bits 4:0 of the write data (also of
  `csrrs`/`csrrc` data) select it; the index is not stored. Enable IRQ n:
  `csrs 0xBE0, (n/16) | (1 << (n%16 + 16))`; read: `csrrs rd, 0xBE1, n/16`, shift right 16.
- MEIPRA 0xBE3: the same window, four 4-bit priorities per window (index i: IRQs 4i to
  4i+3); numerically higher is more urgent (the SDK's convention is the opposite).
- MEINEXT 0xBE4: NOIRQ 31, IRQ 10:2 (the number << 2), UPDATE 0 (write 1, self-clearing).
  The read and the UPDATE must be one instruction (`csrrsi rd, 0xBE4, 1`): the accessor
  offers that as one operation.
- MEICONTEXT 0xBE5: PPPREEMPT 31:28, PPREEMPT 27:24, PREEMPT 20:16, NOIRQ 15, IRQ 12:4,
  MTIESAVE 3, MSIESAVE 2, CLEARTS 1 (W1, self-clearing), MRETEIRQ 0. Hardware pushes the
  priority stack on entry to the MEIP vector and pops it on `mret` when MRETEIRQ is set.
- Standard: `mie.MEIE` (11), `mip.MEIP`; MEIPA filtered by MEIEA and priority drives MEIP.

**Sources disagree.** Table 432 (MEICONTEXT.PREEMPT) says that with MEINEXT empty
"`ppreempt` is set to one level greater than the maximum interrupt priority"; 3.8.6.1.5 says
UPDATE with NOIRQ writes 0x10 to PREEMPT. The model follows the prose. Also ambiguous:
MEIFA bits "clear automatically when the corresponding interrupt is sampled from MEINEXT",
without saying whether a read without UPDATE samples: the model clears on a read with
UPDATE only, and no test depends on the other reading (phase 15).

**Driver shape.** `riscv::xh3irq::setup(config)` with the PLIC's `config` (sources as IRQ
numbers 0-51, first sink line): priorities through MEIPRA, MEIEA bits set, the external
handler installed, `mie.MEIE` set. The handler drains with `csrrsi meinext, 1` until NOIRQ,
at most 52 reads plus one (the PLIC's P9R-15 bound); each IRQ taken has its MEIEA bit
cleared and is raised on its sink line (MEIPA is level and there is no claim).
`enable_line` sets the MEIEA bit again (the PLIC's claim-completion contract, the same
API). No preemption at first (`mstatus.MIE` stays clear in the handler), so MEICONTEXT save
and restore are not needed. A forced interrupt (MEIFA) on a spare line 46-51 gives a
software-raised line for tests.

**Model.** A host class implementing the CSR accessor concept (`read_set`, `read_clear`,
`write`, `read_next_update`): the 52-bit arrays with the window semantics (index stored
nowhere; bits 15:5 ignored), MEIPA from scripted levels OR MEIFA, MEINEXT's selection
(highest priority, lowest number as tie-break, the PPREEMPT filter), UPDATE's effect on
MEICONTEXT, MEIFA clearing on UPDATE. The real accessor is inline `csrrs`/`csrrc`/`csrw`
with the CSR as an immediate, checked compiled for RV32 Hazard3 in an asm check like
`gpio_asm_check`.

**Test plan.** Accept: an IRQ enabled and asserted is raised once; two pending come out
highest priority first, equal priority lowest number first. Refuse: setup panics on IRQ 52
or above, more than `max_sources`, a priority above 15 (as the PLIC's). Late: a source
deasserted between MEIP and the MEINEXT read gives NOIRQ (spurious, counted). Twice: a
level source still asserted is not raised again until `enable_line`; MEIFA set twice
raises once. Never: MEINEXT never reporting NOIRQ (model) stops at the bound. Exhaustion:
all 52 pending drain in one pass. No fuzz.

**Size.** S-M (a header and source, the model, an asm check; no QEMU run possible).
**Order.** No dependencies. It does not make a Hazard3 composition (the RP2350 RISC-V boot
is phase 15).

### RP2350 TRNG as the constrained profile's entropy source

**State.** Nothing in the tree. `hal/rp2350` has the reset bits (`rp2350.hpp`: `trng = 25`,
`sha256 = 17`, lines 91-99) and `resets<B>`; `models.hpp`/`model_bus.hpp` are the model
pattern. Entropy is `random::entropy_source` (`fill(span) -> bool`,
`libraries/core/random/include/vtr/random/entropy.hpp:23-27`) and
`random::hardware_source<Hw>` (`hardware.hpp`: per-word retries, a repetition test,
all-zero and all-one words discarded); `hal/bcm2835`'s `rng.hpp` (`rng_hw`) is the precedent.

**Sources.** RP2350 datasheet, release 9, 12.12 (12.12.1: 192-bit EHR, about 7.5 kb/s at
150 MHz; 12.12.2: chain length 0-1 and SAMPLE_CNT1 20-25 for about 2 ms per block;
12.12.3 operation; 12.12.4: generation can take over 100 times the mean; 12.12.4.1 the boot
ROM's raw-samples-into-SHA-256 method; 12.12.5 registers, tables 1372-1385); 3.2
(TRNG_IRQ 39); 7.5 RESETS (TRNG bit 25, held in reset at power-up). NIST SP 800-90B 4.4.
QEMU: no RP2350.

**Registers** (base 0x400F0000, 32-bit): RNG_IMR 0x100 (reset 0xF, all masked), RNG_ISR
0x104 (RO: VN_ERR 3, CRNGT_ERR 2, AUTOCORR_ERR 1, EHR_VALID 0), RNG_ICR 0x108 (W1C for bits
3, 2, 0; AUTOCORR_ERR clears only with a TRNG reset, and the block stops producing until
then), TRNG_CONFIG 0x10C (RND_SRC_SEL 1:0), TRNG_VALID 0x110, EHR_DATA0-5 0x114-0x128 (0
until valid; reading EHR_DATA5 last clears all six), RND_SOURCE_ENABLE 0x12C, SAMPLE_CNT1
0x130 (reset 0xFFFF: very slow; at least 17 if the von Neumann stage is bypassed),
AUTOCORR_STATISTIC 0x134, TRNG_DEBUG_CONTROL 0x138 (bypasses 3:1; leave 0), TRNG_SW_RESET
0x140 (the boot ROM reads it back twice after writing: "a fixed delay is required"),
TRNG_BUSY 0x1B8, RST_BITS_COUNTER 0x1BC, RNG_VERSION 0x1C0. No DMA, no barriers.

**Design choice to record.** (a) Arm's method: health tests on, wait for EHR_VALID, take
192 conditioned bits, retry on failure. (b) The boot ROM's and SDK's: checks bypassed, raw
samples hashed with SHA-256. (a) needs only the TRNG and keeps the hardware's health tests,
though the datasheet distrusts the von Neumann stage; (b) needs SHA-256 (the block or
`libraries/security/crypto`). Recommend (a) with `hardware_source`'s checks on top, and
record (b) as the alternative.

**Driver.** `rp2350::trng<B>`: `start()` releases RESETS bit 25, writes TRNG_SW_RESET,
TRNG_CONFIG 0, SAMPLE_CNT1 (20-25), RNG_ICR 0xF, RND_SOURCE_ENABLE 1. `read` waits for
EHR_VALID or an error with a bound (well over the 100-times-mean tail: about 200 ms at
150 MHz), reads EHR_DATA0-5 in order, hands out three 64-bit words; VN_ERR or CRNGT_ERR is
cleared, counted, and the block restarted; AUTOCORR_ERR resets the block once and fails if
it returns. An `rp2350::trng_hw` adapter feeds `random::hardware_source`. Synchronous, as
the concept is: milliseconds of polling at boot, once; an asynchronous refill on TRNG_IRQ
is later work.

**Model** (in `hal/rp2350/tests/`): the block held in reset until RESETS releases it; a
generation taking a scripted number of status reads; EHR reading 0 until valid and cleared
by the EHR_DATA5 read; VN and CRNGT failures discarding the block; AUTOCORR_ERR sticky until
TRNG_SW_RESET; SAMPLE_CNT1 below 17 with the bypass as misuse; RND_SRC_EN required.

**Test plan.** Accept: 48 bytes (an HMAC-DRBG seed) from 2 blocks. Refuse: AUTOCORR_ERR
after a reset (`fill` false). Late: a block at 100 times the mean completes inside the
bound; one past it fails, not hangs. Twice: the same 192 bits never handed out twice (a
model repeating a block is caught by the repetition test). Never: EHR_VALID never set,
RESETS never releasing. Exhaustion: VN/CRNGT failures past `max_discards`. Health: an
all-zero block with EHR_VALID set discarded. No fuzz. `rp2350_target_probe` compiles it at
the real base.

**Size.** S. **Order.** No dependencies. It gives the RP2350 composition its source, not
mps2-an505 or riscv32-virt (no TRNG under QEMU): only the RP2350's "no entropy" lines change.

## RP1 (Pi 5) against register models

Sources:

- **[RP1]** *RP1 Peripherals*, build 2023-11-07 (b9b6f74), release 1.1 "final draft",
  https://datasheets.raspberrypi.com/rp1/rp1-peripherals.pdf (93 pages; the
  pip.raspberrypi.com RP-008370 URL is the same document): 2.2 (Table 1, address map),
  2.3.1 (Table 2, peripherals), 2.4 (atomic aliases), 2.5 (clocks), 3.1 (GPIO, Tables
  4-21), 3.3 (RIO), 3.4 (PWM, Tables 24-50), 3.5 (I²C), 3.6 (SPI), 3.7 (I²S), 3.8 (TICKS),
  6.1-6.2 (PCIe endpoint, Tables 86-91), 9 (DMA). **Not documented there:** the RESETS
  block (0x40014000), the CLOCKS_MAIN registers (2.5.6 gives the base and points at
  Linux), the ADC (only its base), the RIO offsets, the DMA handshake table (ch. 9 refers
  to one that is absent), BAR0's contents and the MSI-X vector table; no DesignWare register
  tables for I²C, SSI, I²S or the AXI DMAC.
- **Linux, behavioural references only**, raspberrypi/linux `rpi-6.12.y`:
  `drivers/mfd/rp1.c` (endpoint, MSI-X, IACK), `include/dt-bindings/mfd/rp1.h` (block
  offsets in BAR1, 61 interrupt sources, 64 DMA handshakes), `include/linux/rp1_platform.h`,
  `drivers/clk/clk-rp1.c`, `drivers/pinctrl/pinctrl-rp1.c`, `drivers/pwm/pwm-rp1.c`,
  `drivers/hwmon/rp1-adc.c`, `arch/arm64/boot/dts/broadcom/{rp1.dtsi,bcm2712-rpi-5-b.dts,
  bcm2712.dtsi}`, `drivers/dma/dw-axi-dmac/`, `drivers/spi/spi-dw.h`,
  `drivers/i2c/busses/i2c-designware-core.h`. Mainline `drivers/misc/rp1/rp1_pci.c` agrees
  with the downstream driver where both exist.
- **Public documentation of the same Synopsys IP** (the databooks are not public): RP2350
  datasheet 12.2 (DW_apb_i2c in full; `hal/rp2350`'s `i2c.hpp` drives it) and 12.4 (the ADC;
  RP2040 datasheet 4.9 is the closer match); RP2040 datasheet 2.15 (the clock generator
  design RP1's follows); Intel's Agilex 5 HPS TRM (814346: DW_axi_dmac register pages,
  CH1_CFG2 at channel base + 0x20, confirmed by search); Intel's Cyclone V/Arria 10 HPS
  TRMs (DW_apb_ssi, DW_apb_i2c) and the Kendryte K210 SDK headers (`dmac.h`, `spi.h`,
  `i2c.h`, `i2s.h`, Apache-2.0): not fetched here.
- **QEMU 11.1.4** models nothing of RP1 and has no Pi 5 machine; `raspi4b` removes the
  BCM2711 PCIe node (`hw/arm/raspi4b.c:66-71`). The only relevant DesignWare model is
  `hw/i2c/designware_i2c.c` (master only; slave logs unimplemented at 423), wired only into
  the RV64 `tt-atlantis` machine (`hw/riscv/tt_atlantis.c:56-60`); `hw/pci-host/designware.c`
  is a DW PCIe root complex, not RP1's endpoint. No DW_apb_ssi, DW I2S or DW_axi_dmac model.
  **Every RP1 item is register-model-only until phase 15.**

Facts every RP1 item shares:

- **Addresses.** Peripherals at RP1 address 0x4000_0000 (40-bit system address
  0xc0_4000_0000, which RP1's own DMA uses, [RP1] 2.3.1). The host reaches them through
  BAR1 at `rp1_addr - 0x4000_0000` (`rp1.h`: IO_BANK0 0x0d_0000, PCIE_CFG 0x10_8000, DMA
  0x18_8000), and the 64 KiB shared SRAM through BAR2. The Pi 5 tree places BAR1 (4 MiB)
  and BAR2 (64 KiB) back to back at PCIe 0x0. Three 32-bit non-prefetchable BARs ([RP1]
  6); BAR0's contents are undocumented: find the MSI-X table and PBA from the capability.
- **Firmware precondition.** Linux refuses RP1 when BAR1 is 64 KiB or less ("Not
  initialised - is the firmware running?", `rp1.c:268`): RP1's M3 firmware resizes BAR1,
  started by the Pi 5's bootloader. The model offers both states; a bare-metal image relies
  on the firmware having run (a hardware assumption, phase 15). Identity: vendor 0x1de4,
  device 0x0001, revision 2 (C0); SYSINFO CHIP_ID (BAR1 + 0x0) 0x20001927 for C0
  (0x10001927 B0); PLATFORM (+0x4) bit 1 ASIC, bit 0 FPGA.
- **Atomic aliases** ([RP1] 2.4): blocks marked "Atomic Y" in Table 2 have +0x1000 XOR,
  +0x2000 SET, +0x3000 CLR write aliases; a read at +0x1000 peeks without advancing a FIFO
  (legal, unlike the RP2350's). **Sources disagree for PCIE_CFG:** Linux (downstream and
  mainline) writes MSIX_CFG through +0x800 (set) and +0xc00 (clear) (`rp1_pci.c:21-22`,
  `rp1.c:52-54`). Recommendation: plain stores to MSIX_CFG (the endpoint layer is its only
  writer; IACK self-clears), so neither reading is relied on. Non-atomic blocks (UART, SPI,
  I²C, I²S, DMA, ETH) take plain read-modify-write. `vtr/rp2350/testing/model_bus.hpp`
  already implements the three aliases over a `regs::sim_space` (it faults alias reads,
  which RP1 must allow at +0x1000): reuse or extract it.
- **Ordering** (decision 0095). Host register writes are posted PCIe writes; [RP1] 3.3.1.2
  recommends Device-nGnRE, and writes pipeline (about 1 us each way; a read is a round trip,
  2 us or more; ASPM adds about 2-5 us to the first access, 3.3.1.3). Register-only
  sequences need no `hal/barrier` call. A read of the same block after a write proves the
  write arrived (PCIe reads do not pass posted writes): use it where a write must have
  taken effect before a time is taken. Writes to different APB blocks may land in either
  order inside RP1: an IACK may overtake the source's clear and produce a spurious MSI
  (6.2), so drivers tolerate a vector with nothing pending. A dropped link reads all ones:
  every status decoder treats 0xffff_ffff as "device gone", never as "every bit set".
- **DMA coherency.** RP1's masters (its DMAC, SDIO, USB, GEM) reach host RAM through the
  root complex's inbound window: PCIe 0x10_0000_0000 maps to CPU 0x0 for 64 GiB
  (`bcm2712.dtsi` pcie2 `dma-ranges`). pcie2 has no `dma-coherent` and no `iommus`
  (`bcm2712.dtsi:526-563`): treat it as **non-coherent with an offset** (bus = phys +
  0x10_0000_0000) through a `machine::linear_dma_domain` with that window.
  `platform::pci_dma()` today is identity and coherent only, and refuses otherwise
  (decision 0090): RP1 needs the translating, non-coherent domain, the shape
  `hal/bcm2835`'s DMA uses. MSIs go to the BCM2712 MIP at PCIe 0xff_ffff_f000 (64 vectors,
  GIC SPI 128-191): a phase-15 block; on the model the MSI is a callback.

### RP1 endpoint layer (BARs, sub-devices, MSI-X aggregation, resets and clocks)

**State.** Nothing in the tree. `pci::testing::sim_config` says "a simulated device (the
RP1 endpoint) can sit behind it" (`sim_config.hpp:9-10`); `pci` has MSI-X
(`read_msix`/`enable_msix`) and capability walks.

**Registers** (PCIE_CFG, BAR1 + 0x10_8000, [RP1] 6.1 Table 86):

| Offset | Name | Access, fields |
|---|---|---|
| 0x004 | CONTROL | RW; bit 2 APP_LTSSM_ENABLE (reset 1), bit 0 APP_REQ_RETRY_EN; the firmware's, not the host's |
| 0x008 + 4n, n 0-63 | MSIX_CFG_n | RW; 0 ENABLE, 1 TEST (ORed with the source), 2 IACK (self-clearing: unmask), 3 IACK_EN; 14:12 TC; 18:16 FUNC |
| 0x108, 0x10c | INTSTATL/H | RO; raw state of sources 0-31, 32-63 |
| 0x1a8-0x1b4 | INTR/INTE/INTF/INTS | the block's own interrupt |

Sources (`rp1.h`; [RP1] 6.2 says 61 vectors): 0 IO_BANK0, 1-2 IO_BANK1/2, 3 AUDIO_IN, 4
AUDIO_OUT, 5 PWM0, 6 ETH, 7-13 I2C0-6, 14-16 I2S0-2, 17-18 SDIO0-1, 19-24 SPI0-5, 25 UART0,
26-29 TIMER0-3, 30-34 USBHOST0, 35-39 USBHOST1, 40 DMA, 41 PWM1, 42-46 UART1-5, 47-48
MIPI0-1, 49 VIDEO_OUT, 50-51 PIO, 52 ADC_FIFO, 53 PCIE_OUT, 54-56 SPI6-8, 57 PROC_MISC, 58
SYSCFG, 59 CLOCKS_DEFAULT, 60 VBUSCTRL. Semantics ([RP1] 6.2): an MSI is sent on a rising
edge only; RP1's lines are levels (except the USB host vectors). With IACK_EN the vector
masks itself when it fires and is unmasked by writing IACK; a line still high at IACK sends
a new MSI. Without IACK_EN a level line that never drops sends no second MSI (6.2's
"stuck" race). So every level source runs with IACK_EN, and IACK is written after the
sub-driver's `poll()` (Linux's order, `rp1.c:164-176`).

Clocks (CLOCKS_MAIN, BAR1 + 0x1_8000; from `clk-rp1.c` only, the RP2040 2.15 design): per
generator CTRL (11 ENABLE, 9:5 AUXSRC, low bits SRC), DIV_INT (8-bit for most, 16-bit for
GP0-5 and PWM, 24-bit for clk_sys), DIV_FRAC (16 bits, GPn and PWM only), SEL (one-hot
readback). PLL_SYS/AUDIO/VIDEO at +0x8000/+0xc000/+0x10000: CS (31 LOCK, REFDIV), PWR
(power-downs 0-5), FBDIV_INT, FBDIV_FRAC, PRIM (POSTDIV1 18:16, POSTDIV2 14:12), SEC (DIV
12:8, 16 RST). Frequency counter FC0 at 0x21c-0x238 (FC0_STATUS DONE 4, RUNNING 8). Linux
bounds every lock and FC wait at 100 ms. xosc 50 MHz; clk_sys 200 MHz ([RP1] 2.5.1-2.5.2).
**Resets:** the RESETS block has no public description, and Linux's RP1 drivers never
write it. Per-block reset is each block's own (I²C IC_ENABLE abort, SSI SSIENR = 0,
DMAC_RESET); whole-chip reset is the root port's secondary bus reset
(`pci::reset_secondary_bus`). A gap to record, not to guess.

**Design.** A new hal/rp1 (one component, a header per block, a decision record):
`rp1::endpoint` takes a `pci::device` and the platform's MSI-X binding. Bring-up checks
vendor, device, revision, BAR1 above 64 KiB and CHIP_ID, maps BAR1 and BAR2, enables MSI-X
with every entry masked, and hands out sub-devices as values: a block's register window (a
`regs` bus, claimed once, like `gpio::claims`), its source (an `exec::interrupt_source`
line plus the IACK hand-back), its DMA domain, and its clock rate. A vector is unmasked only
for a claimed source (an unclaimed block costs no vector and no code).

**Model.** A new tests/sim_rp1.hpp: a `sim_config` function (the ids above, MSI-X with 61
entries in BAR0, three BARs; BAR1 64 KiB or 4 MiB) plus an MMIO dispatcher for BAR1/2
routing `offset >> 14` to per-block models and decoding bits 13:12 as the alias. The
endpoint's own blocks: SYSINFO, PCIE_CFG (IACK masking and the rising-edge rule),
CLOCKS_MAIN with PLL lock after a set time, the SRAM. MSI delivery is a callback recording
(vector, address, data); a "link down" switch makes every BAR read all ones and drops
writes (as `sim_config`'s `failed`). Every later RP1 block model plugs into this framework.

**Tests.** Accept: bring-up on a C0; sub-devices claimed at the right offsets; an MSI for a
claimed level source; IACK after the handler; a second assertion during the handler
regenerating the MSI. Refuse: wrong vendor, device or revision; B0 CHIP_ID; BAR1 64 KiB;
no MSI-X capability; a block claimed twice; fewer vectors than claimed sources (the
platform's MSI allocator full). Late: a PLL locking after the bound (refused, clock
unchanged); an IACK overtaking the clear (a spurious MSI handled). Twice: an MSI for an
already-serviced vector; enable twice. Never: an MSI that never arrives (the sub-driver's
bound polls the source; nothing waits forever on the vector); the link dropping
mid-operation (all ones reported as gone, no spin). Fuzz: `rp1_fuzz` drives bring-up and
the dispatcher with arbitrary BAR read values (CHIP_ID, INTSTAT, all ones), as
`xhci_event_fuzz` does. Footprint: an image with no RP1 links none of it.

**Builds on** `pci` (MSI-X, capability walk, `sim_config`), `regs`, `machine`
(`linear_dma_domain`, interrupt lines), `io`'s interrupt source; it implements no I/O
concept (it is the resource model the blocks take from). On hardware it needs
`platform::pci_dma` to grow the translating non-coherent domain, and a BCM2712 MIP driver
(phase 15).

**Size L.** Depends on PCIe enumeration (landed) and the translating DMA domain; precedes
every other RP1 item.

### RP1 GPIO, pin mux and pads

**Registers** ([RP1] 3.1.4, Tables 6-21; IO_BANK0 BAR1 + 0xd_0000, PADS_BANK0 +0xf_0000,
SYS_RIO0 +0xe_0000, all atomic):

- IO_BANK0: GPIOn_STATUS at 8n (RO: 9 OUTTOPAD, 13 OETOPAD, 17 INFROMPAD, 20 EDGE_LOW, 21
  EDGE_HIGH, 22 LEVEL_LOW, 23 LEVEL_HIGH, 24/25 filtered edges, 26/27 debounced levels, 28
  IRQCOMBINED, 29 IRQTOPROC); GPIOn_CTRL at 8n + 4 (4:0 FUNCSEL, reset 0x1f = none; 11:5 F_M
  filter constant, reset 4; 13:12 OUTOVER, 15:14 OEOVER, 17:16 INOVER (0 peripheral, 1
  invert, 2 low/disable, 3 high/enable); 20-27 interrupt enables (Table 8 says IRQMASK_*,
  Linux IRQEN_*: same meaning, 1 = included); 28 IRQRESET (self-clearing, clears the edge
  latches); 31:30 IRQOVER). INTR 0x100, PROC0_INTE/F/S 0x104-0x10c, PROC1 0x110-0x118,
  PCIE_INTE 0x11c, PCIE_INTF 0x120, PCIE_INTS 0x124 (a bit per pin, 27:0).
- FUNCSEL values are Table 4's a0-a8 columns; software GPIO is a5 = SYS_RIO
  (`pinctrl-rp1.c`: `RP1_FSEL_GPIO 0x05`). 28 pins on the header bank; banks 1 (6 pins,
  +0x4000) and 2 (20 pins, +0x8000) are "reserved for internal use" ([RP1] 3.1; Linux
  exposes 54 pins): the driver gives out bank 0 only.
- PADS_BANK0: VOLTAGE_SELECT 0x00 (1 = 1.8 V thresholds; with 3.3 V on the bank it may
  damage the chip, 3.1.3), GPIOn at 0x04 + 4n: 0 SLEWFAST, 1 SCHMITT (reset 1), 2 PDE, 3 PUE
  (reset varies by pin), 5:4 DRIVE (2/4/8/12 mA, reset 4 mA), 6 IE (reset 0), 7 OD (reset
  1). No ISO bit (the RP2350's pads have one; otherwise they match bit for bit).
- SYS_RIO0: OUT 0x00, OE 0x04, input 0x08 (offsets from `pinctrl-rp1.c` only; [RP1] 3.3
  names OUT, OE, NOSYNC_IN and SYNC_IN without offsets: which of 0x08 and 0x0c is
  synchronised is unconfirmed). Writes through the SET/CLR/XOR aliases.

**Behaviour to model.** Edge events latch in STATUS until IRQRESET; level events are not
latched (3.1.2). A pin is an input only with IE = 1 and an output only with OD = 0, and the
reset pad (IE 0, OD 1) means the pad is written before FUNCSEL (as `hal/rp2350`'s `gpio.hpp`
does for ISO). Filter and debounce count IO_BANK0 ticks (TICKS 3.8). Level interrupts need
IACK_EN on vector 0 (3.1.2).

**Concepts** (decision 0088): `digital_input`, `digital_output` and **`toggle_output`**
(RIO's XOR alias toggles in one posted store, unlike the BCM2835), `pin_mux`,
`pad_control`, `edge_input` through vector 0. A static pin's write is one store of a
constant to the RIO SET or CLR alias (an asm check like `bcm2835_gpio_asm_check`). A
write followed by a read returns the pin's state only after the write's round trip
(3.3.1.1).

**Tests.** The `gpio` contract suite with static and run-time pins against the model.
Plus: pad before function (the model records a pin driven before its pad was set);
VOLTAGE_SELECT written only from the composition's bank voltage, never inferred; an edge
between two waits not lost; a burst coalesced; IRQRESET clearing only that pin's latch; a
level interrupt still high regenerating the MSI through IACK; a spurious vector; all-ones
status (link down) not delivered as 28 edges; a bank 1 pin refused; a function not in
Table 4 refused. Exhaustion: the claims. The status decoder goes into `rp1_fuzz`.

**Builds on** the endpoint layer and `libraries/platform/gpio`; model patterns from
`vtr/bcm2835/testing/gpio_model.hpp` and `vtr/rp2350/testing/models.hpp` (same IO_BANK0
shape and override encodings; IRQOVER moves from 29:28 on the RP2350 to 31:30 here).

**Size M.** After the endpoint layer.

### RP1 DesignWare SSI (SPI) and DesignWare I²C

**SSI** (DW_apb_ssi v4.02a, [RP1] 3.6; SPI0 at BAR1 + 0x5_0000 ... SPI7 0x6_c000, SPI8
0x4_c000; not atomic; `rp1.dtsi` maps 0x130 bytes). Instances (3.6.1): SPI0 master, 4 CS,
quad; SPI1 3 CS dual; SPI2, SPI3, SPI5, SPI8 2 CS dual; SPI6 3 CS dual; SPI4 and SPI7
slaves. Bank 0 carries SPI0-5. **Sources disagree:** `rp1.dtsi` gives SPI0 `num-cs = <2>`,
[RP1] 4. Clocked from clk_sys 200 MHz. Registers (`spi-dw.h`, matching the public DW_apb_ssi
documentation): CTRLR0 0x00 (DFS 3:0, FRF 5:4, SCPH 6, SCPOL 7, TMOD 9:8, SRL 11, DFS_32
20:16 on v4), CTRLR1 0x04 (NDF), SSIENR 0x08 (0 disables and flushes; most registers
writable only while disabled), SER 0x10, BAUDR 0x14 (even, 0 stops SCLK), TXFTLR/RXFTLR
0x18/0x1c, TXFLR/RXFLR 0x20/0x24, SR 0x28 (0 BUSY, 1 TFNF, 2 TFE, 3 RFNE), IMR/ISR/RISR
0x2c-0x34, clears 0x38-0x48, DMACR/DMATDLR/DMARDLR 0x4c-0x54, IDR 0x58, VERSION 0x5c, DR
0x60, RX_SAMPLE_DLY 0xf0. The FIFO depth is not in [RP1]: probe TXFTLR at bring-up (Linux's
method). **The chip-select problem:** the DW master drives SS_n only while its TX FIFO
holds data, so an under-run releases the chip select mid-transaction; over PCIe a refill
costs microseconds, so the `spi` concept's "chip select once for all segments" needs a GPIO
chip select (Linux on the Pi 5 uses `cs-gpios`) or DMA. Recommendation: GPIO chip select by
default; native SS only for transactions that fit the FIFO; confirm on silicon (phase 15).

**I²C** (DW_apb_i2c v2.02, [RP1] 3.5; I2C0-6 at BAR1 + 0x7_0000 ... 0x8_8000; four on bank
0; I2C6 has no DMA; 32-entry FIFOs; standard, fast, fast-plus; master or slave; 7-bit
addresses in master mode (3.5.1), so the concept's 10-bit addresses are refused). Registers
as the RP2350 datasheet 12.2 documents them: IC_CON 0x00, IC_TAR 0x04, IC_DATA_CMD 0x10 (8
CMD read, 9 STOP, 10 RESTART), SS/FS SCL HCNT/LCNT 0x14-0x20, IC_INTR_STAT/MASK/RAW
0x2c-0x34, RX_TL/TX_TL 0x38/0x3c, clears 0x40-0x68, IC_ENABLE 0x6c (1 ABORT), IC_STATUS
0x70, TXFLR/RXFLR 0x74/0x78, SDA_HOLD 0x7c, TX_ABRT_SOURCE 0x80, DMA_CR 0x88, SDA_SETUP
0x94, ENABLE_STATUS 0x9c, FS_SPKLEN 0xa0 (reset 7), COMP_PARAM_1 0xf4, COMP_VERSION 0xf8,
COMP_TYPE 0xfc (QEMU's `designware_i2c.c:21-154` has the same map). Pads: pull-up, slow
slew, Schmitt (3.5.1.3).

**Concepts:** `spi` and `i2c` (0088), interrupt-woken through vectors 7-13 and
19-24/54-56. Bounds are in time, not poll counts (a status read over PCIe is 2 us or
more; `hal/rp2350`'s `i2c.hpp` `max_polls` would scale wrongly).

**Models.** SSI: configuration writes gated by enable (violations), FIFOs with thresholds,
TMOD modes, SS asserted only while the TX FIFO is non-empty (so a dropped chip select
between refills is caught), under-run, RXOI when the host is late. I²C:
`vtr/rp2350/testing/i2c_model.hpp` already models DW_apb_i2c as a master (NAK, arbitration,
stretch, SDA stuck, TX_ABRT flushing until IC_CLR_TX_ABRT is read): adapt it (32-entry
FIFOs, interrupts, virtual time) rather than write a second; the lead decides whether to
extract a shared `dw_apb_i2c` model.

**Tests.** The `spi` and `i2c` contract suites. SSI: a transaction longer than the FIFO
with the host late (native SS drops; GPIO CS holds), each mode and word size 4-32, BAUDR odd
or zero refused, a slave instance refused as a master, CS counts per instance, RXOI
reported. I²C: NACK of address and data (TX_ABRT_SOURCE attribution), arbitration loss, a
stretch past the bound (ABORT), an ABORT that never completes (the bound, then IC_ENABLE
reset and bus recovery: check COMP_PARAM_1 and IC_ENABLE bit 3 on v2.02), 10-bit refused,
repeated START across segments, I2C6 asked for DMA refused. Twice: a second transaction
queued. Never: no interrupt (the time bound). Exhaustion: FIFOs full; vectors.
TX_ABRT_SOURCE decoding goes into `rp1_fuzz`.

**Builds on** the endpoint layer, RP1 GPIO (pin mux, pads, GPIO chip selects), `spi`,
`i2c`. DMA mode waits for the RP1 DMA item.

**Size L**, split as SSI (M) and I²C (M), which run in parallel after GPIO.

### RP1 PWM, I²S, clock outputs, and the ADC with its temperature sensor

**PWM** ([RP1] 3.4, Tables 24-50; PWM0 BAR1 + 0x9_8000 (bank 0: GPIO 12-15 a0, 18-19 a3),
PWM1 0x9_c000; atomic; clk_pwm up to 150 MHz, Linux uses 50 MHz). GLOBAL_CTRL 0x00 (3:0
CHANn_EN; 31 SET_UPDATE, self-clearing: enables, PHASE, CTRL and COMMON_RANGE take effect
together only on SET_UPDATE), FIFO_CTRL 0x04 (4:0 LEVEL, 5 FLUSH, 6 FLUSH_DONE, 15:11
THRESHOLD, 20:16 DWELL_TIME, 31 DREQ_EN), COMMON_RANGE 0x08, COMMON_DUTY 0x0c, DUTY_FIFO
0x10, per channel at 0x14 + 16n: CTRL (2:0 MODE: 0 zero, 1 trailing edge, 2 phase-correct,
3 PDM, 4 MSB serialiser, 5 PPM, 6 leading edge, 7 LSB serialiser; 3 INVERT; 4 BIND; 5 USEFIFO
(BIND = 0 with USEFIFO = 1 is "unpredictable"); 6 SDM; 7 DITHER; 8 FIFO_POP_MASK; 15:12
SDM_BITWIDTH; 31:16 SDM_BIAS), RANGE, PHASE (not above RANGE), DUTY. RANGE and DUTY take
effect at the channel's next counter overflow. INTR/INTE/INTF/INTS 0x54-0x60 (0
FIFO_UNDERFLOW, 1 OVERFLOW, 2 EMPTY, 3 FULL, 4 DREQ_ACTIVE, 5-8 CHANn_RELOAD).
**Ambiguities:** whether a period is RANGE or RANGE + 1 counts (3.4.4.1 "increments until it
reaches RANGE. It then reloads at 0"; Linux writes `period / clk_period` without a -1,
`pwm-rp1.c:95`); Linux masks MODE as 1:0 where Table 31 has 2:0. The model picks one
reading of the period and says so; phase 15 checks it. The `pwm` concept fits: `apply`
completes at the next overflow (the RELOAD interrupt marks it).

**I²S** ([RP1] 3.7; DesignWare I2S 1.11a; I2S0 0xa_0000 clock producer, 4 channels; I2S1
0xa_4000 consumer, 4; I2S2 0xa_8000 consumer, 2; I2S0 and I2S1 share pins (GPIO 18-27
a2/a4); 16-deep FIFOs; 32-bit words; one interrupt; two DMA handshakes each; clk_i2s from
the audio PLL, 12.288 MHz typical, 2.5.4). Registers are not in [RP1]: the DW map (IER 0x00,
IRER 0x04, ITER 0x08, CER 0x0c, CCR 0x10, RXFFR 0x14, TXFFR 0x18; per channel at 0x20 +
0x40n: LRBR/LTHR, RRBR/RTHR, RER, TER, RCR, TCR, ISR, IMR, ROR, TOR, RFCR, TFCR, RFF, TFF;
RXDMA 0x1c0, TXDMA 0x1c8; COMP_PARAM_1/2 0x1f4/0x1f0) from Linux's `sound/soc/dwc/local.h`
and the K210 SDK's `i2s.h` (to fetch). The block does I²S framing only: the concept's
justified and DSP/TDM formats are refused. At 48 kHz stereo a 16-deep FIFO needs service
every ~160 us; over PCIe the realistic data path is DMA. Underrun and overrun are TOR and
ROR, reported as `discontinuity`.

**Clock outputs** (`clk-rp1.c` only): CLK_GP0-5 at CLOCKS_MAIN + 0x174 + 16n (CTRL, DIV_INT
16-bit, DIV_FRAC 16-bit, SEL), GPCLK_OE_CTRL at +0x000; pins GPCLK0 GPIO 4 (a0) and 20
(a3), GPCLK1 GPIO 5 (a0), 18 (a8) and 21 (a3), GPCLK2 GPIO 6 (a0) (Table 4).
`design/hardware/gpsdo-hat-research/r2-pi.md` already uses these facts.

**ADC and temperature sensor** (`rp1-adc.c` only; the RP2040 4.9 layout): BAR1 + 0xc_8000,
atomic. CS 0x00 (0 EN, 1 TS_EN, 2 START_ONCE, 3 START_MANY, 8 READY, 9 ERR, 10 ERR_STICKY,
14:12 AINSEL, 20:16 RROBIN), RESULT 0x04 (12 bits), FCS 0x08 (0 EN, 1 SHIFT, 2 ERR, 3
DREQ_EN, 8 EMPTY, 9 FULL, 10 UNDER, 11 OVER, 19:16 LEVEL, 27:24 THRESH), FIFO 0x0c (15 ERR,
11:0 value), DIV 0x10 (23:8 integer, 7:0 fraction), INTR/INTE/INTF/INTS 0x14-0x20. Channels
0-3 external, 4 the sensor; vref 3.3 V on the Pi 5; clk_adc 50 MHz. Temperature (Linux,
RP2040 4.9.5): T = 27 - (V - 0.706) / 0.001721 °C, constants unverified on RP1 (phase 15).
Linux's READY wait is 10 register reads with no time bound (`rp1-adc.c:73-81`): vtr bounds
it in time. ERR is a convergence error: the sample is refused. [RP1] 3.3.1.1 warns that
polling the ADC's status slows RIO (a shared APB splitter): prefer the FIFO and its
interrupt (source 52).

**Concepts:** `pwm`, `i2s` (0088); GPCLK is a clock-output API like 13f's BCM GPCLK item;
the ADC is a sensor reading in the BCM2835 thermal driver's shape (`temperature()` with a
refusal on error); no portable ADC concept exists (the decision record says so).

**Tests.** PWM: the `pwm` contract suite; each MODE's waveform from the model's counter;
SET_UPDATE applying enables and phases together; a DUTY change only at overflow; FIFO
under-run; BIND = 0 with USEFIFO refused; PHASE above RANGE refused; clk_pwm not running
refused. I²S: the `i2s` contract suite (I²S format; others refused); TOR/ROR as
discontinuities; I2S1/2 as consumers with no clock (a bound); I2S0 and I2S1 claimed on the
same pins refused. GPCLK: 16.16 divider quantisation, output enabled only after the
generator runs, an unlocked parent PLL refused. ADC: one-shot per channel, ERR refused,
READY never set (the bound), the FIFO with threshold and overflow, the temperature
conversion against a `long double` reference at several voltages. Fuzz: ADC FIFO entries
(device input with an error flag) into `rp1_fuzz`.

**Builds on** the endpoint layer (CLOCKS_MAIN; sources 5/41, 14-16, 52), RP1 GPIO, `pwm`,
`i2s`; I²S needs the RP1 DMA item for continuous streams.

**Size L** as one item; split as PWM + GPCLK (M), ADC + sensor (S), I²S (M, after DMA).

### RP1 DMA controller

**Facts** ([RP1] 9): Synopsys DW_axi_dmac "version 1.02a-lp02", eight channels (1-2 with
8-beat FIFOs, 3-8 with 4-beat), one 128-bit AXI master, channel abort, no locking, block
size up to 2^18 - 1 elements, clk_dma 100 MHz, registers at BAR1 + 0x18_8000 (not atomic).
One interrupt (source 40). Per-channel read bandwidth 500-600 Mb/s over PCIe, writes about
2 Gb/s. Handshakes (`rp1.h`, 64): I2C0-5 RX/TX 0x00-0x0b, SPI0-5 RX/TX 0x0c-0x17, PWM0
0x18, UART0 0x19-0x1a, AUDIO_IN 0x1b-0x1c, AUDIO_OUT 0x1d, PWM1 0x1e, I2S0-2 0x1f-0x24,
UART1-5 0x25-0x2e, ADC 0x2f, DMA_TICK0/1 0x30/0x31, SPI6-8 0x32-0x37, PIO 0x38-0x3f.

**Sources disagree.** `rp1.dtsi` says `snps,axi-dma-1.01a` where [RP1] says 1.02a-lp02;
`snps,block-size = 0x40000` (2^18) where [RP1] says 2^18 - 1 (consistent once BLOCK_TS is
read as count - 1, as Linux writes it). Linux uses a hybrid layout: with 8 channels the
legacy channel-enable map (DMAC_CHEN 0x18: 7:0 enable, 15:8 enable write-enable, 23:16
suspend, 31:24 suspend write-enable), but with 64 handshakes (more than 16) the CFG2 layout
for CH_CFG (`dw-axi-dmac-platform.c:1572-1585`: SRC_PER at CFG2_L bit 4, DST_PER at bit 11,
TT_FC and handshake selects in CFG2_H). Which layout the silicon has is the highest-risk
reading in this group: the model implements Linux's, and the driver reads DMAC_COMPVER and
refuses a version it was not written for.

**Registers** (`dw-axi-dmac.h`; the Agilex 5 TRM for CFG2): DMAC_ID 0x00, COMPVER 0x08, CFG
0x10 (0 DMAC_EN, 1 INT_EN), CHEN 0x18, INTSTATUS 0x30, COMMON_INTCLEAR 0x38,
COMMON_INTSTATUS_ENA 0x40, COMMON_INTSIGNAL_ENA 0x48, COMMON_INTSTATUS 0x50, RESET 0x58.
Channel n at 0x100 + 0x100n: SAR 0x00, DAR 0x08 (64-bit), BLOCK_TS 0x10 (count - 1), CTL
0x18 (64-bit: masters, SINC/DINC, widths, MSIZEs; CTL_H 30 LLI_LAST, 31 LLI_VALID), CFG
0x20 (multi-block type: linked list), LLP 0x28 (64-byte aligned), STATUS 0x30, SWHS
0x38/0x40, INTSTATUS_ENA 0x80, INTSTATUS 0x88, INTSIGNAL_ENA 0x90, INTCLEAR 0x98. A
linked-list item is 64 bytes, little-endian: SAR, DAR, BLOCK_TS (lo, hi), LLP, CTL (lo,
hi), SSTAT, DSTAT, status (lo, hi), reserved; the DMAC clears LLI_VALID (writes back) when
it consumes an item.

**Ordering and coherency.** LLIs and buffers in host RAM are read by RP1 through the
non-coherent offset window: write the LLIs, clean them and the source through the domain,
`dma_wmb()`, then the CHEN write (posted). Completion: read INTSTATUS/CH_INTSTATUS (a
non-posted read returns only after RP1's earlier upstream writes), `dma_rmb()`, invalidate
the destination, then read data and write-backs; `dma_rmb()` again before handing a buffer
back. RP1's DMA reaches its own peripherals at 0xc0_4000_0000 + offset and host RAM at
0x10_0000_0000 + phys. An alternative avoiding PCIe reads of LLIs: LLIs in the 64 KiB SRAM
(BAR2, system address 0xc0_2000_0000), written by posted host writes, with a read-back of
BAR2 before CHEN. The decision record picks; the model supports both.

**Model.** The engine in virtual time: channel state machine (enable, suspend, abort,
disable), LLI fetch with LLI_VALID checks and write-back, block counts, per-handshake DREQ
from the peripheral models (I²C/SSI/PWM FIFOs, DMA_TICK), interrupt bits (block done,
transfer done, decode, slave, LLI-invalid errors). It sits on the cache model
`vtr/bcm2835/testing/dma_model.hpp` uses, with the window offset, so a missing clean or
invalidate is caught; it records a CHEN write with no `dma_wmb` since the LLI writes
(`VTR_BARRIER_TRACE`).

**Tests.** Accept: memory-to-memory through host RAM; a chain of LLIs; a peripheral
transfer paced by a handshake (SSI TX, I²C RX); a DMA_TICK-paced transfer. Refuse: a single
block over 2^18 elements (a copy API splits instead); an address outside the window; I2C6
asked for DMA; an unknown COMPVER. Late: a peripheral that stops requesting (the bound,
then abort with the bytes moved); an abort that does not complete (the bound, then
DMAC_RESET). Twice: a channel enabled while running (refused: CHEN reads back busy); a
completion seen twice (generation IDs). Never: no interrupt (the bound polls
CH_INTSTATUS). Exhaustion: all eight channels claimed. Errors: an LLI with LLI_VALID
clear; a source address error. Coherency: the `bcm2835_dma_test` trio (non-coherent domain
maintained; coherent maintains nothing; a domain that maintains nothing is caught). Fuzz:
`rp1_dma_fuzz` (or part of `rp1_fuzz`) feeds write-backs and status words to the completion
decoder: device-written memory is untrusted input.

**Builds on** the endpoint layer (source 40, BAR2, the translating non-coherent domain),
`machine`, `hal/barrier`; mirrors `hal/bcm2835`'s `dma.hpp` shape (`dma_channel`, copies,
DREQ-paced transfers, cancel with bytes moved). The data path for RP1 I²S and for SSI
transfers longer than the FIFO.

**Size L.** After the endpoint layer; in parallel with GPIO and SSI/I²C; before I²S.

### Shared RP1 model framework

GPIO, PADS, RIO, PWM, ADC and CLOCKS are atomic APB blocks (one alias decoder); SSI, I²C
and I²S are DW APB FIFO blocks with DREQ outputs (one FIFO-with-handshake helper the DMA
model consumes). The endpoint layer's worker builds the dispatcher, alias decoder, MSI
callback and link-down switch once.
