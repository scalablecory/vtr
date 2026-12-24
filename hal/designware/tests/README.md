# designware tests

What each test covers; the README's Verification summarises it.

- `designware_i2c_test` (23 cases): decision 0088's I²C contract polled, by interrupt and
  without lines; the SCL counts across clocks; start's checks; a block whose
  IC_COMP_PARAM_1 reads 0, refused without the config's FIFO depth and run within it;
  attach's refusals and the rate cap; IC_CON written disabled once per rate; transfers
  past the FIFOs both ways with the RX FIFO never overfilled and the interrupt mask zero
  when idle; probes; NAKs after a repeated START and past the first FIFO's worth; a
  stretch within the bound; SDA held for good (nine pulses, `bus_stuck`) and for three (a
  STOP, the transfer again); an idle bus left alone; SCL held (ABORT, forced disable,
  `bus_stuck`, then working); no lines; a queued transfer's cancel making `poll()` due; a
  start during a transfer refused, and a bound device's transfer failing at once after a
  refused restart; a dropped link.
- `designware_ssi_test` (21 cases): the SPI contract on native and GPIO selects, polled
  and by interrupt; the FIFO and word-size probes; the divider; CTRLR0 per mode, and SSTE
  cleared on a block that resets it to 1; attach's refusals; a native select's one burst
  and its refusal past the FIFO; GPIO transfers past the FIFO, TX and RX FIFOs of
  different depths, a FIFO running dry, setup, hold and idle times, active high; 4 and
  32-bit words; a queued transfer's cancel making `poll()` due, and a canceled idle wait not
  delaying another device; a second start as for I²C; a dropped link.
- `designware_i2s_test` (21 cases): decision 0088's I²S contract polled and by interrupt;
  the build read from COMP_PARAM and start's refusals (all ones, no direction, a narrow APB
  or word); a direction the block lacks; open's refusals (format, widths, role, a rate off
  the bit clock, no clock, in use); CCR's WSS and WLEN per width; 24- and 32-bit samples
  both ways, extremes included; writes past the FIFO in order with no gap, by interrupt in
  a poll per chunk; polled at next_due() alone with neither FIFO running dry or over, and
  writes with no read; underrun, overrun and RXFO within a read reported and counted, polled
  and by interrupt, and no underrun or overrun when the next operation is queued from the
  last one's completion; cancel of a playing write (stopped at a
  frame, the next following on) and of a filling read; stop (clocks off at once, what moved
  reported, a fresh stream after); the target role timing out at its bound without a clock
  and running with one; TXFO with a read going on; a dropped link; the interrupt mask while
  streaming, idle and closed; a full queue.
- `designware_dma_test` (27 cases), over `axi_dmac_model` with memory and a FIFO peripheral
  behind its port, in lockstep: start (reset, DMAC_EN, INT_EN only for interrupts) and its
  refusals (a bad config, all ones, a reset that never ends, busy while claimed); a queue
  config `valid()` refuses (every transfer `invalid_argument`); claims
  (once, past the channels, misaligned, unreachable); copies polled and by interrupt (the
  line low after); a block split into chained items, each written back; odd sizes in
  bytes; begin's refusals (widths, bursts, priority, handshake, alignment, too many items,
  busy); to and from a peripheral in bursts and singles with no overflow or empty read; an
  engine error with what moved, then a working transfer; an unreachable destination; the
  bound; a cancel in flight and a queued one, each making `poll()` due; a destination that
  shares a cache line, refused over a domain that is not coherent; the abort when the disable is ignored; a
  wedged channel (fault, leases kept, the next refused); stale tickets; a dropped link;
  an item without LLI_VALID; DMA_TFR with the enable held (the driver disables the channel
  before reporting done); the barrier before the enable and no register written while a
  channel runs; the decoders; release of a running channel. The domain's maps and unmaps
  balance in each.
- `designware_ssi_dma_test` (17 cases), `ssi_controller` with `ssi_axi_dma` over
  `ssi_model` and `axi_dmac_model` in lockstep: `ssi_dma_config::valid()`; the SPI contract on native and GPIO selects,
  polled and by interrupt (RXOI included); a native select carrying 300 bytes in one select
  (byte accesses to DR, write segments' bytes kept, the fill word out during reads, DMACR
  cleared, the RX FIFO within its depth, few wakes by interrupt); a slow TX channel (the
  FIFO's lead before SER keeps one select); a slow RX channel (the end waits for the last
  word in memory); DMATDLR and DMARDLR on 8-, 16- and 32-entry FIFOs; a GPIO select's setup
  time with the FIFO filled first; a chain's error before the select (fault, not the bound)
  and after it (fault, then a working transfer); a channel that will not stop (the lease kept, FIFO-sized
  transfers still served, longer ones fault); a lease the domain refuses (the FIFO path on a
  GPIO select, `unsupported` past the FIFO on a native one); a read into a shared cache line
  the same way, a write from one by DMA; the bound; a dropped link.
- `designware_fuzz`: hostile status registers for each controller, and for DW_axi_dmac its
  registers and the items written back after each enable, with its decoders on raw input;
  every transfer and stream operation ends within its bound, moving no more than it has.
- `mutations.json`: run with `tools/mutate.py --spec hal/designware/tests/mutations.json`;
  every entry is killed.
