# 0098: DesignWare I²C and SPI blocks: one shared component, bounds in time, refusals before the bus

- Status: proposed
- Date: 2026-12-13
- Phase: 13f
- Governs: `hal/designware/`, `hal/rp1/include/vtr/rp1/i2c.hpp`, `hal/rp1/include/vtr/rp1/spi.hpp`, `hal/rp2350/include/vtr/rp2350/i2c.hpp`

May be renumbered at merge if another record takes 0098 first.

## Context
RP1 carries seven DW_apb_i2c and nine DW_apb_ssi instances (RP1 Peripherals 3.5, 3.6); the
RP2350 carries two DW_apb_i2c (its datasheet 12.2), driven today by `hal/rp2350`'s
synchronous `serial_bus` master with poll-count bounds. RP1 documents neither block's
registers: the RP2350 datasheet documents DW_apb_i2c and the RP2040 datasheet DW_apb_ssi
v4.01a (4.10), and RP1's are v2.02 and v4.02a. Decision 0088 gives the I²C and SPI
controller concepts and their contract suites; decision 0096 item 4 keeps failures as
values until 13j's E6. Three choices are open: where the drivers live, how their waits are
bounded, and what a native SPI chip select may carry, since DW_apb_ssi releases SS_n when
its TX FIFO runs dry.

## Alternatives
- Place: (a) drivers inside `hal/rp1`, a second DW_apb_i2c beside rp2350's (two copies
  that diverge); (b) a `hal/designware` component over any `regs::bus`, with RP1 attaching
  a claimed block and the RP2350's master taking its register map and SCL counts from it
  (chosen); (c) also porting the RP2350's master onto the async controller (its HAT
  composition is synchronous; 0088's consequences leave it unported).
- Bounds: (a) poll counts, as rp2350's master (a count means a different time on every
  bus and poll rate); (b) time from the composition's clock, with `next_due()` saying when
  to poll (chosen).
- Native chip selects: (a) refill the FIFO from interrupts and accept a dropped select when
  the host is late (a device sees two transactions); (b) carry only what fits the FIFO in
  one burst, refusing more as `unsupported` before the bus moves, and offer GPIO selects for
  anything else (chosen); (c) GPIO selects only (wastes the instances' SS_n pins for short
  transfers).

## Decision
- **1. One component**: DW_apb_i2c and DW_apb_ssi live in `hal/designware`, over any
  `regs::bus`; a chip's driver attaches a block (its registers, clock rate and interrupt)
  and names no register. The RP2350's synchronous master uses its register map, SCL counts
  and recovery-lines concept.
- **2. Bounds in time**: every wait (IC_ENABLE_STATUS, progress while a target stretches,
  the ABORT, a transaction's whole time, the bus clear's steps) is a duration on the
  composition's clock; `poll()` never spins, and `next_due()` gives the next check.
- **3. Failures are completions**: NAKs, arbitration loss, a stretch past the bound,
  a stalled block and a stuck bus complete the transfer with their error and the bytes known
  to have moved (from TX_FLUSH_CNT for I²C); the block is left disabled.
- **4. Bus clear**: with recovery lines, SDA held low is freed by up to nine SCL pulses and
  a STOP (UM10204 3.1.16); a transaction that had moved nothing runs once more; SCL held low
  is `bus_stuck`.
- **5. Native selects carry one FIFO burst**: words go in with SER clear, then SER selects
  the line; a longer transaction, an active-high select, or setup and hold past half a clock
  are `unsupported` at attach or submission; GPIO selects carry the rest.
- **6. Readings from Linux are marked**: every constant or behaviour taken from Linux's
  i2c-designware or spi-dw rather than a public document says `unverified:` and is on the
  README's "To verify on hardware" list.

## Consequences
One driver per block serves RP1 and any later SoC with these blocks. Compositions supply a
clock and poll on the block's interrupt or at `next_due()`. A device on a native select that
needs more than 32 words in one select needs a GPIO pin. The RP2350 master keeps its poll
counts until it is ported (an open item). Revisit if hardware shows SER does not hold
words, or SS_n does not follow the FIFO.

## Evidence
RP2350 datasheet 12.2 (IC_TX_ABRT_SOURCE's TX_FLUSH_CNT, IC_ENABLE_STATUS, 12.2.13 bus
clear); RP2040 datasheet 4.10 (DW_apb_ssi, SS_n held while the FIFO holds data); RP1
Peripherals 3.5.1 (32-entry FIFOs, spike suppression) and 3.6.1 (chip selects per
instance). Tests: `designware_i2c_test`, `designware_ssi_test`, `rp1_i2c_test`,
`rp1_spi_test` (2026-12-13).
