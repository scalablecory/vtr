# rp1

Status: experimental (0.1.0). Decision 0097.

Names: target `vtr::rp1`, include `<vtr/rp1/...>`, namespace `vtr::rp1`.

The Raspberry Pi RP1 (the Pi 5's I/O chip) as the host sees it over PCIe: the endpoint
layer every RP1 block driver takes its resources from. It identifies the function, maps
its BARs, hands each block out once with its registers, clock and interrupt sources,
routes those sources' MSI-X vectors to platform lines with RP1's acknowledge scheme,
recovers the chip after a reset, and programs its PLLs and clock generators. It drives no
block itself (GPIO, SPI, I²C, PWM, I²S, ADC, DMA, USB and Ethernet are their own drivers),
and it ships the simulated RP1 those drivers' tests run on.

- Identification: vendor, device, revision C0, CHIP_ID, and RP1's firmware having run.
- BAR1 (the blocks), BAR2 (the shared SRAM) and the MSI-X table mapped through the host
  bridge's windows.
- Blocks claimed once as move-only handles; 2.4's XOR, set and clear aliases where a block
  has them; each block's RP1 system address for DMA.
- One MSI-X vector per source, routed to any platform line (several may share one); level
  sources masked when they fire and re-armed by an acknowledge, edge sources not.
- Polled operation when no MSI-X table or message is available.
- Whole-chip reset recovery: stop, secondary bus reset, a bounded wait for the firmware.
- PLLs reprogrammed with a bounded lock wait that restores the old setting on timeout;
  generator dividers, sources and enables.

API: `vtr/rp1/rp1.hpp` (`identify`, `map_bars`, `chip<W>`, `peripheral<W>`,
`firmware_wait`, `wait_for_firmware`), `vtr/rp1/blocks.hpp` (`block_id`, `info`,
`clock_id`, the identity constants), `vtr/rp1/clocks.hpp` (`pll_lock`, `read_pll`,
`set_divider`, `set_generator`, `read_generator`), `vtr/rp1/testing/rp1_model.hpp`
(`testing::rp1_model`).

```cpp
const auto info = rp1::identify(dev);                       // after pci::assign
auto bars = rp1::map_bars(*info, platform::pci_bridge(), platform::map_mmio);
rp1::chip<rp1::mmio_window<>> chip;
chip.start(dev, *info, *bars);
auto i2c = chip.claim(rp1::block_id::i2c0);                 // once; in_use after
i2c->route(0, platform::interrupt_lines{}, line);            // MSI-X vector 7 -> line
// the I²C driver runs over i2c->registers() at i2c->clock_hz(); after its poll():
i2c->acknowledge(0);
```

Example: `examples/rp1_example.cpp` (bring-up on the simulated bus, a claim, one
interrupt handled).

Standards: Raspberry Pi, *RP1 Peripherals*, build 2023-11-07 (b9b6f74), release 1.1:
2.2 (Table 1), 2.3.1 (Table 2), 2.4, 2.5, 6, 6.1 (Tables 86 to 91), 6.2. RP2040 datasheet
2.17 and 2.18 for the clock generator and PLL design the RP1's follows. PCI Express Base
6.0 7.7.2 (MSI-X).

Untrusted input: RP1's configuration space and BAR registers (IDs, BAR sizes, the MSI-X
capability, CHIP_ID, INTSTAT, a PLL's status), fuzzed by `rp1_fuzz`.
Footprint gate: `rp1_footprint`

## Files
- `include/vtr/rp1/rp1.hpp`: the bring-up, `chip`, `peripheral`, `firmware_wait`, errors,
  PCIE_CFG's and SYSINFO's registers, `mmio_window`.
- `include/vtr/rp1/detail/chip.hpp`: their template bodies.
- `include/vtr/rp1/blocks.hpp`: the identity, Table 2's blocks with their sources and
  clocks, the default clock rates.
- `include/vtr/rp1/clocks.hpp`: the PLL and generator registers, `pll_lock`, the
  generator functions.
- `include/vtr/rp1/testing/rp1_model.hpp`: the simulated RP1 on
  `pci::testing::sim_config`: configuration space, the BAR dispatcher with 2.4's aliases,
  the MSI-X table and PBA, the SRAM, the link-down switch.
- `include/vtr/rp1/testing/block_models.hpp`: `block_device` (what a later block model
  implements), `sim_block` (a `regs::sim_space` as a block), and the SYSINFO, PCIE_CFG,
  CLOCKS_MAIN and PLL models.
- `tests/fixture.hpp`: a root port with the model below it, assigned from bus address 0.
- `tests/mutations.json`: the mutations `rp1_test` kills.

### For the RP1 block drivers
A block driver is written against 0088's concept for its bus and constructed from a
`peripheral<W>` (keeping it, so the block stays claimed): `registers()` is its
`regs::bus`, `atomic(alias)` its aliases, `clock_hz()` its interface clock,
`system_address()` the address RP1's DMA uses for it, `route`, `acknowledge` and
`pending` its interrupt. Its tests build `tests/fixture.hpp`'s shape, attach the block's
model (a `block_device`) with `rp1_model::attach`, and raise its source with
`rp1_model::set_source`.

## Ownership, interrupts, allocation
Nothing is allocated. The chip holds the windows it was started with; a peripheral holds a
pointer to its chip, which must outlive it and is neither copied nor moved. Destroying a
peripheral masks its routed vectors and frees its block. The platform's interrupt handler
only raises its line (`exec::interrupt_source`); the block driver's `poll()` then reads
its block and calls `acknowledge`. The chip and its peripherals are used from one core.

### Errors
Every operation returns `rp1::result` (decision 0096 item 4 until 13j's E6). Outcomes
(class 2): `not_rp1` from `identify` (another function), `no_msi` and `no_vector` from
`route` (the caller polls instead). Failures (class 6): `unsupported`,
`firmware_not_running`, `bar_unassigned`, `map_failed`, `device_gone` (a register read all
ones), `not_started`, `busy`, `in_use`, `invalid_argument`, `timeout`. A refused `start`,
`claim` or `route` changes nothing the caller can see; `pll_lock`'s timeout leaves the old
setting programmed.

## Limits and frames
- 88 blocks in BAR1 plus the SRAM; 61 sources; 64 MSIX_CFG registers. A platform line is
  below 255.
- `firmware_wait`: 1 s by default, polled every 1 ms. `pll_lock`: 100 ms, polled every
  10 us. Both are steppers (no blocking) with blocking forms for boot.
- No coroutines.

## Known hazards
- **Clock rates are what the composition says.** `peripheral::clock_hz` answers from the
  chip's table (the datasheet's and device tree's rates); after reprogramming a generator
  the composition must call `chip::set_clock_hz`, or drivers attached after compute
  dividers from the old rate. clk_dma, clk_i2s and clk_adc start unknown (0).
- **Several sources on one line** each cost their drivers a poll per MSI on that line.

### To verify on hardware
The model's readings that the datasheet does not settle (phase 15 on a Pi 5):
- PCI IDs 1de4:0001, revision 2 for C0, CHIP_ID 0x20001927 (C0) and 0x10001927 (B0).
- The MSI-X table's place and size (the model puts 64 entries in BAR0) and its PBA.
- BAR1 is 64 KiB or less until RP1's firmware has run, and the firmware sizes it again
  after a secondary bus reset (and how long that takes: the 1 s bound is a guess).
- The source numbering (`blocks.hpp`, from the Linux driver's bindings), which block owns
  MIPI0/1 and VIDEO_OUT, and that INTSTATH's bits 29 to 31 read 0 on a live link.
- IACK written with ENABLE in one store re-arms a vector masked by an earlier MSI.
- Which clock times each block 2.5 does not place (taken as clk_sys), and the default
  rates of clk_dma, clk_i2s and clk_adc.
- Every CLOCKS_MAIN and PLL offset and field in `clocks.hpp` (from the Linux driver's
  behaviour): FBDIV_INT's width, the PWR bits, PRIM's post dividers, SEC, DIV_FRAC in the
  top half, SEL one-hot, the SRC and AUXSRC parent indices; that the PLL locks within
  100 ms.
- That `exac` (0x4040_0000) lies outside a 4 MiB BAR1.
- That RP1 has no INTx (6 names MSI-X only) and no MSI capability.

## Not supported
- RP1's RESETS block (0x4001_4000): it has no public register description, so blocks are
  reset by their own drivers and the chip by the root port's secondary bus reset.
- INTx and MSI: RP1 offers MSI-X; without it the chip runs polled (`route` is `no_msi`).
- CLOCKS_MAIN's frequency counter and resus, clocks_video, the PLLs' secondary and phase
  outputs, and the rate of a generator from its parents (the parent tables are not
  public): `read_generator` reports the selected index and the divider.
- The PCIE_CFG registers the firmware owns (link, PHY, power management, DBI).
- RP1's own DMA reaching host memory needs a translating, non-coherent DMA domain from the
  platform (`platform::pci_dma` offers only the identity one today).

## Verification
- `rp1_test` (49 cases): identification and its refusals (vendor, device, revision, BAR1
  of 64 KiB, an absent BAR, a table that does not fit, a dead function); `map_bars` through
  the Pi 5's outbound window and its refusals; start, start twice, a clock table refused,
  the table clamped to the capability, stop with and without
  claims; claims once, move, release, a block past BAR1, the SRAM; the aliases; an MSI per
  rising edge, IACK re-sending while high, an event during the handler, an IACK overtaking
  the clear, acknowledging twice, a source already high at routing, edge sources, routing
  refusals, a small table, polled operation, unrouting and destruction, rerouting, a
  dropped link; `firmware_wait` done, timed out, gone, not an RP1; a whole reset; the
  block table; PLL validity, lock, integer and fractional power, a lock that never comes,
  an invalid setting, a dead PLL; generator dividers and their refusals.
- `rp1_fuzz`: a hostile configuration space and BARs; every wait ends within its bound.
- Mutations: `tests/mutations.json` (`tools/mutate.py --spec`), each killed by `rp1_test`.

## Benchmarks
See `rp1_bench` (an acknowledge plus a pending check, and a claim and release, over the
model). First numbers: not taken on a quiet machine (another build-heavy agent running).
