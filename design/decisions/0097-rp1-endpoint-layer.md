# 0097: The RP1 endpoint layer: blocks claimed once, one vector per source, polled fallback

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-13
- Phase: 13f
- Governs: `hal/rp1/`

May be renumbered at merge if another record takes 0097 first.

## Context
Phase 13f's RP1 endpoint layer heads the chain of RP1 work (GPIO, SSI, I²C, PWM, I²S, ADC,
DMA, the DWC3 USB hosts, the GEM; phase 13k's Pi 5 bring-up), so its hand-off is what those
drivers are written against. RP1 is one PCIe function (RP1 Peripherals, release 1.1,
chapter 6): BAR1 holds every block (2.3.1, Table 2), BAR2 the 64 KiB SRAM; 61 interrupt
sources each drive an MSI-X vector configured in PCIE_CFG (6.1, Table 89), with an optional
self-mask and acknowledge (IACK) per vector because the sources are levels and an MSI is
sent only on a rising edge (6.2). The datasheet documents MSI-X only (6: "Integrated MSIx
capability"; no INTx or MSI), not the RESETS block, not the CLOCKS_MAIN registers (2.5.6
points at Linux), not the source numbering, and not the PCI IDs. QEMU models nothing of RP1.
Research: `research/drivers-13f.md`, "RP1 (Pi 5) against register models".

## Alternatives
- Hand-out: (a) raw offsets in BAR1 that each driver adds to a base; (b) a claim per block
  returning a move-only handle with its window, aliases, clock, sources and system address
  (chosen: a block driven twice is refused, as `gpio::claims` does for pins, and a dropped
  handle frees its vectors); (c) type-level claims (a block's handle as a distinct type):
  no run-time check, but every composition would spell 88 types.
- Interrupts: (a) one platform line for the whole chip, demultiplexed from INTSTAT in the
  endpoint (costs a PCIe read pair per interrupt and an endpoint-owned dispatch table of
  callbacks); (b) each source's own vector routed to a platform line the composition picks,
  several sources free to share a line (chosen: no dispatch in the endpoint, no callback
  storage; the platform's line count, 64 on GICv2m and the BCM2712 MIP, covers the sources
  a Pi 5 composition uses).
- Without MSI-X: refuse the chip (the Linux driver's choice) or run polled (chosen: every
  sub-driver already bounds its waits, and `pending(k)` reads INTSTAT; nothing is lost but
  latency). INTx is not offered: the datasheet does not say RP1 has it.
- Resets: write RESETS (0x4001_4000) from a guess at its layout (refused: undocumented, and
  the Linux drivers never touch it), or reset the whole chip through the root port's
  secondary bus reset with a bounded wait for RP1's firmware to size BAR1 again (chosen).
- Clocks: compute each block's rate from CLOCKS_MAIN at claim time (needs the parent tables,
  which are undocumented and only partly known), or keep a rate table in the chip, seeded
  with the datasheet's and the device tree's rates and corrected by the composition after
  it reprograms a generator (chosen).

## Decision
- **1. Bring-up order**: `identify` (IDs, revision C0, BAR1 above 64 KiB, the MSI-X
  capability), `map_bars` (BAR1, BAR2, the table, through the host bridge), `chip::start`
  (decoding and mastering on, CHIP_ID C0, every MSIX_CFG and table entry masked, MSI-X
  enabled). A test passes the model's windows to `start` in place of `map_bars`'.
- **2. Claims**: `chip::claim(block_id)` hands a block out once as a move-only
  `peripheral`; destroying it masks its routed vectors and frees the block. `stop` is
  refused while any block is claimed. The chip must outlive its peripherals.
- **3. Vectors**: `peripheral::route(k, lines, line)` programs vector (first source + k)
  with `lines.message_for(line)`; level sources run with IACK_EN (and IACK is written at
  routing), edge sources (the USB hosts') without. `acknowledge(k)` writes IACK after the
  sub-driver's poll; an unrouted source costs nothing and is polled with `pending(k)`.
- **4. Failures are values** (decision 0096 item 4 until 13j's E8): routing refused
  (`no_msi`, `no_vector`) and `not_rp1` are outcomes (class 2); the rest are class 6.
  INTSTATH and CHIP_ID read as all ones are `device_gone`, never data.
- **5. Whole-chip reset**: `stop`, `pci::secondary_reset` on the root port,
  `firmware_wait` (bounded, 1 s by default), assignment, then bring-up again.
- **6. Clocks**: the chip's rate table (`chip_config::clock_hz`, `set_clock_hz`) answers
  `peripheral::clock_hz`; `pll_lock` reprograms a PLL powered down and restores the old
  setting if LOCK does not come within its bound (100 ms); generators are divided and
  switched by plain writes. Register layouts not in the datasheet follow the Linux
  driver's behaviour and are listed in the README's "To verify on hardware".
- **7. The model**: `vtr/rp1/testing/rp1_model.hpp` is public, beside
  `pci::testing::sim_config`: every RP1 block driver's tests attach their block's
  `block_device` to it and get the dispatcher, the atomic aliases, the MSI path and the
  link-down switch.
- **8. GPIO level waits beyond decision 0088**: a bank-0 pin with edges has
  `wait_level(level)`, which 0088's `edge_input` (edge-only) lacks. IO_BANK0's level events
  are not latched and IO_BANK0 is a level source with IACK_EN, so a pin held at an enabled
  level re-sends its MSI at every acknowledge: a level interrupt left on would hold the
  single core in a poll loop. The wait therefore enables its pin's level bit only while a
  task waits, completes at once (without enabling anything) when RIO_IN already shows the
  level, and is disabled in `poll` before the acknowledge that would re-send. One waiter
  per pin (`busy` for a second); destroying or giving back the pin ends it with `disarmed`.
  Whether 0088 grows a shared `level_input` concept is left to the next GPIO driver with
  level detection (BCM2835's GPHEN/GPLEN, unused today; the RP2350's IO_BANK0, the same
  design as RP1's): phase 13f's open sub-item under "RP1 GPIO, pin mux and pads".

## Consequences
- An RP1 block driver takes a `peripheral<W>` (or its `registers()` window and clock) and
  routes its own sources; it never sees BAR offsets or MSIX_CFG.
- A composition chooses lines for the sources it uses; sharing a line costs the drivers a
  spurious poll, never a lost interrupt (IACK re-sends while a source is high).
- On hardware it needs `platform::pci_dma` to offer RP1's translating, non-coherent domain
  and a BCM2712 MIP driver for the lines (phase 13k item 15), then phase 15's hardware.
- Revisit when RESETS or CLOCKS_MAIN gets a public description, or when a Pi 5 shows a
  register here differs.

## Evidence
- RP1 Peripherals, build 2023-11-07 (b9b6f74), release 1.1: 2.2, 2.3.1 Table 2, 2.4, 2.5,
  6, 6.1 Tables 86 to 91, 6.2; read 2026-12-13.
- `rp1_test` over the model (49 cases), `rp1_fuzz`, `hal/rp1/tests/mutations.json`.
- Linux `drivers/mfd/rp1.c`, `drivers/clk/clk-rp1.c` and `rp1.dtsi` (rpi-6.12.y), read as
  behaviour only for the source numbering, IDs and clock register layout.
