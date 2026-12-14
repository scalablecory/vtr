# designware tests

What each test covers; the README's Verification summarises it.

- `designware_i2c_test` (19 cases): decision 0088's I²C contract polled, by interrupt and
  without lines; the SCL counts across clocks; start's checks; attach's refusals and the
  rate cap; IC_CON written disabled once per rate; transfers past the FIFOs both ways with
  the RX FIFO never overfilled and the interrupt mask zero when idle; probes; NAKs after a
  repeated START and past the first FIFO's worth; a stretch within the bound; SDA held for
  good (nine pulses, `bus_stuck`) and for three (a STOP, the transfer again); an idle bus
  left alone; SCL held (ABORT, forced disable, `bus_stuck`, then working); no lines; a
  dropped link.
- `designware_ssi_test` (16 cases): the SPI contract on native and GPIO selects, polled and
  by interrupt; the FIFO and word-size probes; the divider; CTRLR0 per mode; attach's
  refusals; a native select's one burst and its refusal past the FIFO; GPIO transfers past
  the FIFO, TX and RX FIFOs of different depths, a FIFO running dry, setup, hold and idle
  times, active high; 4 and 32-bit words; a dropped link.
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
- `designware_fuzz`: hostile status registers for each controller; every transfer and
  stream operation ends within its bound, moving no more than it has.
- `mutations.json`: run with `tools/mutate.py --spec hal/designware/tests/mutations.json`;
  every entry is killed.
