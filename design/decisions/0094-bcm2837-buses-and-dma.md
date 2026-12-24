# 0094: The BCM2837's SPI, AUX SPI and BSC I²C drivers and the legacy DMA engine

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-13
- Phase: 13f
- Governs: `hal/bcm2835/`, `libraries/platform/i2c/`, `libraries/platform/spi/`

May be renumbered at merge if another record takes 0094 first (0093 is expected to be the timer heap's).

## Context
Phase 13f asks for the BCM2837's bus blocks as no-OS implementations of decision 0088's
concepts (SPI0, the two auxiliary SPI masters, the BSC I²C masters, PCM/I²S, PWM and the
general-purpose clocks), each passing its concept's contract suite against a register
model written from the BCM2835 ARM Peripherals manual and its errata, the BSC also on
QEMU 11's raspi3b; and the legacy DMA engine with tests against cache maintenance
through the DMA domains (decision 0039). QEMU 11 models the BSC (`bcm2835_i2c`), SPI0
without a device model of its FIFO timing, and a synchronous DMA engine; it models no
AUX SPI, PCM or PWM.

Three questions shape the drivers: how a transaction is driven (interrupts or polling),
how the BSC makes a repeated START (the block has no such command), and how a DMA
transfer owns its memory and control blocks on a non-coherent SoC.

## Decision
1. **Polled drivers, one transaction in flight.** Each driver is an `io::event_source`:
   `poll()` moves the active transaction on and completes it; a queue of `Depth` op slots
   (`op_queue`, over `io::op_table`) holds the rest. Every transaction has a bound
   computed from its size and the bus rate (twice the bus time, plus the stretch bound for
   the BSC, plus a slack) and `next_due()` tells the caller when to poll again; a
   transaction past its bound is `timeout`, the block stopped (BSC: C cleared; SPI: TA
   cleared and both FIFOs; AUX SPI: disabled, FIFOs cleared; DMA: paused, the writes in
   flight waited out (bounded), reset). Interrupt wake-up is not offered yet.
2. **The BSC's repeated START** is made the way the block allows: the next segment's DLEN
   and C.ST are written while the controller is still on the current segment, which then
   ends with a repeated START instead of a STOP. The driver queues it once the current
   segment's bytes have all left the FIFO (DLEN counts 0 and TXE), not as soon as they
   are in it (Linux's point): a DLEN read after a NACK then says which segment failed.
   The window is the last byte's time on the wire; a START queued after it is a STOP and
   a new START, counted in `missed_restarts()`, and a START the controller took after
   its STOP (DONE and TA both set) is not started again. A read segment must be the last
   (as in Linux); 10-bit addresses, arbitration loss and bus recovery are unsupported
   (the BSC has no multi-master support and no SCL control; recovery needs the pins as
   GPIO, a composition's job).
3. **Failure attribution on the BSC.** ERR is a NACK. With nothing moved it is
   nack_address; a NACK after a queued START that DLEN shows never began is the previous
   segment's last byte (nack_data); otherwise nack_data at the byte DLEN shows. CLKT is
   clock_stretch_timeout. DONE before every byte moved (or with bytes left in a FIFO) is
   fault.
4. **SPI0** offers what the block has: 8-bit words, MSB first, full duplex, modes 0 to 3,
   chip selects 0 and 1 of either polarity (CSPOLn set at attach, so an active-high line
   idles low before the first transfer), a divider rounded up to even (65536 written as
   0). Chip-select set-up and hold above half a clock are unsupported (the block gives
   about half a clock); idle time is kept by the driver. The FIFO is filled while TXD
   (a full receive FIFO stops the clock, per the manual's RXF). LoSSI, DMA mode and the 3-wire bidirectional mode are not offered.
5. **AUX SPI** (SPI1, SPI2) uses variable-width entries: every word but the last through
   TXHOLD, which keeps the chip select asserted, the last through IO. Words of 1 to 24
   bits, MSB first, modes 0 and 2 (the block has CPOL and the two edges, no CPHA),
   active-low chip selects 0 to 2. AUX_ENABLES is shared with the mini UART and written
   read-modify-write.
6. **DMA.** `dma_channel<B, Domain, Clock, Depth>` drives one legacy channel (0 to 14):
   `copy`, `to_peripheral` and `from_peripheral` (DREQ-paced, the peripheral's address
   fixed). The channel must be in the tree's `brcm,dma-channel-mask` (others are the
   firmware's: `in_use`). Control blocks are caller memory the engine can reach, mapped
   once at `init` (`map_static`, which also checks they are addressable in 32 bits) and
   mapped `to_device` per transfer after they are written, so a non-coherent domain
   cleans them; the source is mapped `to_device` and the destination `from_device` for
   the transfer's life, so the destination is invalidated before and after, and a dirty
   line of it is never written back over the engine's bytes. Lengths are whole words
   (QEMU refuses others); a transfer longer than a block's limit (lite channels 65532
   bytes, or `max_block_bytes`) is a chain. `copy` keeps the destination lease in the
   awaiter until the slot takes it, so a refused or canceled copy gives both back. The
   bound is the length at `min_bytes_per_second` plus a slack; a cancel or the bound
   pauses the channel and reports the bytes moved from CONBLK_AD and TXFR_LEN.

## Consequences
- The register models (`vtr/bcm2835/testing/bsc_model.hpp`, `spi0_model.hpp`,
  `aux_spi_model.hpp`, `dma_model.hpp`) encode readings of the manual that phase 15 must
  check on silicon: the BSC's DLEN counting a byte when it is loaded (not when acknowledged),
  a NACK discarding a queued START and ending with STOP and DONE, DONE staying until
  written 1; the SPI chip select's half-clock lead and lag; the DMA engine's DEBUG.LITE
  bit on channels 7 to 14 and its WAITING_FOR_OUTSTANDING_WRITES behaviour on a pause.
- On QEMU 11 a BSC transfer ends when DLEN reaches 0, so every repeated START is STOP and
  START (`missed_restarts()` counts them), and a data NACK reads as the byte before it
  (QEMU does not decrement DLEN for the NACKed byte but keeps TA). The demo checks the
  EEPROM's data, not the bus shape; the model checks the shape.
- Polling costs a caller loop; interrupt wake-up (BSC, SPI, DMA lines) is future work.
- PCM/I²S, PWM and the GPCLK concept binding are not in this record: see the phase file.

## Alternatives considered
- Queue the BSC's START as soon as the bytes are in the FIFO (Linux): a wider window,
  but a NACK before the restart could not be placed in a segment. Rejected for exact
  attribution; the window is a byte time and a miss still delivers the transaction.
- DMA control blocks in a pool owned by the driver: the driver would need memory the
  engine reaches, which only the composition knows. The caller's span keeps the driver
  allocation-free.
- Interrupt-driven drivers first: QEMU's BSC and DMA raise their lines, but the
  executor's interrupt path differs per platform; polling with bounds gives the same
  contract and lets the tests run in virtual time.
