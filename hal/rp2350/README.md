# rp2350

Status: experimental (0.1.0). Decisions 0025, 0038.

Drivers for the Raspberry Pi RP2350's peripherals, written for the GPSDO HAT (ad-hoc
plan `plan/adhoc/gpsdo-hat.md`, item F2) from the RP2350 datasheet (release 9 of
19 November 2026; section and table numbers below are that release's). Header-only
templates over a `regs` bus: `regs::mmio_bus` at the chip's addresses (`rp2350.hpp`'s
`base::`), register models in the tests. QEMU has no RP2350, so nothing here has run on
the chip: every block is tested against a model written from the datasheet, and the
Cortex-M33 build (`qemu-cortex-m`, the constrained profile's compiler) compiles each one
over the real addresses (`rp2350_target_probe`). The composition root is item F3's.

## Files
- `vtr/rp2350/rp2350.hpp`: block base addresses (2.2), the atomic set/clear/XOR aliases
  (2.1.3) as `set_bits`/`clear_bits`/`xor_bits`, the poll bound `max_polls`, and
  `resets<B>` (7.5: `release` polls RESET_DONE, `hold`, `cycle`).
- `vtr/rp2350/clocks.hpp`: the XOSC (8.2), PLL_SYS and PLL_USB (8.6) and the clock
  generators (8.1). `pll_output_hz` checks 8.6.3's limits (reference at least 5 MHz, VCO
  750 to 1600 MHz, FBDIV 16 to 320, post dividers 1 to 7, the output's maximum);
  `checked_plan<...>()` refuses a plan outside them at compile time. `plan_12mhz` (the
  TCXO) and `plan_10mhz` (the OCXO) both give clk_sys 150 MHz and clk_usb 48 MHz.
  `clocks<B>::start(plan)` brings the tree up from the boot ROM's state;
  `switch_reference(plan, change_xin)` moves every clock to the ROSC through the
  glitchless muxes, stops clk_usb and clk_adc and the PLLs, calls `change_xin` (the board
  flips its XIN select), checks the new XIN with the XOSC's counter, and brings the PLLs
  and clocks back on the new reference. Errors leave the chip on the ROSC (`on_rosc()`).
- `vtr/rp2350/timer.hpp`: TIMER0/TIMER1 (12.8): `count()` reads TIMERAWH, TIMERAWL,
  TIMERAWH and retries on a carry (never the latching TIMELR/TIMEHR pair, which an
  interrupt between its two reads would break); `set_source` (the 1 MHz tick or clk_sys),
  `run_through_debug`, alarms (`arm` reports an alarm already passed rather than leaving
  it to fire 2^32 counts later), interrupts; `start_timer_tick` (8.5) sets the tick
  generator.
- `vtr/rp2350/gpio.hpp`: GPIO functions (9.4), pads (9.6, 9.7), SIO (3.1.3) and the
  per-pin interrupts (9.5) for all 48 pins. `configure` writes the pad with ISO still
  set, then the function, then opens the isolation latch, so the pin never shows a state
  in between; `output(pin, level)` sets the level before the output enable and the
  function, so an output that starts high never pulses low.
- `vtr/rp2350/pio_asm.hpp`: a constexpr encoder for PIO programs (11.4), replacing
  pioasm: labels, `.wrap_target`/`.wrap`, delay and side-set (optional, pindirs), every
  instruction; a mistake makes `program::ok()` false (and `static_assert` stops the
  build for a constant program).
- `vtr/rp2350/pio.hpp`: `pio::block<B>`, one PIO block (11.7): `load` (JMPs relocated,
  overlaps refused), `configure` (CLKDIV, EXECCTRL, SHIFTCTRL, PINCTRL from `sm_config`;
  the state machine restarted and pointed at its wrap target), `exec` and `jump`
  (forced instructions, 11.5.7), `enable(mask)` with the clock dividers restarted in the
  same write (several state machines in lockstep), non-blocking `put`/`get`, FIFO levels
  and sticky flags (`take_flags`), GPIOBASE, the synchroniser bypass, the IRQ flags.
- `vtr/rp2350/pio_programs.hpp`: the measurement core's three programs and their set-up:
  `edge_capture` (rising edges timestamped in clk_sys cycles, two-cycle resolution, a
  32-bit count unwrapped by `resolve` against the 64-bit timer), `pps_divider` (a pulse
  train of an exact period and high time: the OCXO PPS), `pps_placer` (the same with the
  next period's length taken from the TX FIFO: the ensemble PPS placed to a cycle).
  Each program's cycle count is derived in its comments and checked by the model.
- `vtr/rp2350/serial.hpp`: `bus_error`, `bus_result`, `spi_mode`, `spi_config` from
  the HAT drivers' bus interface (`vtr::serial_bus`, `libraries/platform/serial-bus`):
  `spi_master` satisfies `serial_bus::spi_controller`, so `serial_bus::spi_device` and
  the drivers in `hal/ti` and `hal/sciosense` take it as is (checked by static_assert).
- `vtr/rp2350/spi.hpp`: SPI0/SPI1, PL022 SSPs (12.3), 8-bit Motorola frames.
  `spi_rate_for` picks the fastest divider pair whose exact rate is at or below the
  device's limit. `spi_master<B, CS>::transfer(cfg, w, r)` is the bus interface's
  `spi_controller`: one selection, the write clocked out, then zeros while the read is
  collected; mode and divider reprogrammed with the SSP disabled only when they change;
  at most eight frames in flight, so the RX FIFO cannot overrun. A transfer that times
  out stops the SSP and resets the block through RESETS (the PL022 cannot flush its
  FIFOs) before releasing the chip select, so no queued frame goes out later.
  `gpio_chip_selects` are active-low SIO chip selects that start deselected.
  `spi_slave<B>` is SPI0 as the Pi's device: `put` replies, `get` what it sent,
  `take_overrun`.
- `vtr/rp2350/i2c.hpp`: I2C0/I2C1, DW_apb_i2c (12.2), master with 7-bit addresses
  (the HAT's three TMP117s and the Si5340 on I2C1). `i2c_timing_for` gives the SCL
  counts (12.2.14) meeting the mode's minimum low and high times, the spike length (50
  ns) and a 300 ns data hold, at or below the rate; standard, fast and fast-mode plus.
  `i2c_master<B, Lines, Delay>::write_read(addr, w, r)` is `serial_bus::i2c_controller`:
  the transaction as IC_DATA_CMD commands (STOP on the last, at most 16 reads
  outstanding so the RX FIFO cannot overflow), the abort source mapped to `nak_address`,
  `nak_data` or `arbitration`. No progress for `max_polls` reads (a device stretching
  too long, SCL held low) is aborted with IC_ENABLE.ABORT (12.2.10.4); an abort or a
  disable that cannot finish resets the block and reprograms it. `recover()` is 12.2.13's
  bus clear done by hand (this block has no SDA-stuck recovery register): the pins to
  SIO open drain, up to nine SCL pulses until SDA is released, a STOP, the pins back;
  SCL held low cannot be cleared (12.2.13.2) and is `arbitration`. It runs after an
  arbitration loss and after a block reset. `gpio_i2c_lines` are the pins for it.
- `vtr/rp2350/uart.hpp`: UART0/UART1. Each is a PL011 r1p5 with 32-entry FIFOs and
  UARTCLK from clk_peri (12.1), so the port is `hal/arm`'s `arm::pl011::uart` as is
  (`rp2350::uart<B>`; `open(clk_peri_hz, baud)`). Added here: `connect_uart` (the pins
  as function 2, RX pulled up) and `uart_switch`, the HAT's receiver UART (UART1, GPIO
  4 and 5) and its TS5A23157 select (UART_SEL, GPIO 2), kept to the hardware's rules:
  UART1's TX is driven only while the receiver is powered and connected to the RP2350;
  UART_SEL is high only while the receiver is powered and given to the Pi; with the
  receiver unpowered both pins are released with pull-downs; TX is released before
  UART_SEL rises and UART_SEL falls before TX is driven. UART0 (GPIO 0 and 1) is the
  Pi's port.
- `vtr/rp2350/dma.hpp`: the DMA controller (12.6), polled. `dma<B>::start(ch, cfg)`
  programs a channel and triggers it through CTRL_TRIG; `arm` programs it without a
  trigger (AL1_CTRL), for a channel another chains to or `trigger(mask)` starts
  (MULTI_CHAN_TRIGGER). A config the hardware cannot do (a zero count, RP2350-E8; an
  unaligned address or ring; a chain to itself) is refused before anything is written,
  and a running channel or one halted on a bus error is not reprogrammed. `state` is
  idle, running, done (INTR) or error (READ_ERROR or WRITE_ERROR, 12.6.7); `clear_error`
  waits for BUSY low and clears the flags. `abort(mask)` follows 12.6.8.3 with
  RP2350-E5's workaround: EN cleared and CHAIN_TO pointed at the channel itself, then
  CHAN_ABORT written and polled clear, then BUSY, then INTR cleared. DREQ numbers
  (Table 1254) are in `dreq::`. `fifo_ring` streams a peripheral FIFO into a ring of
  2^n words for ever (MODE trigger-self, the write address wrapping): the PIO edge
  captures. The consumer takes words in order from `pending` and is told `overrun` when
  the captures lapped it. `spi_master::start_exchange`, `poll_exchange` and
  `abort_exchange` move a full-duplex SPI frame by two channels paced by the SSP's TX
  and RX requests, the chip select held across it;
  an aborted exchange resets the SSP so nothing queued goes out later.

Example: `examples/rp2350_example.cpp` (the TCXO to OCXO switch over the clock model).

Untrusted input: none (registers of the chip's own peripherals; no parser of external data)
Footprint gate: `rp2350_footprint`

## Ownership and lifetime
The drivers hold their bus handles and a few words of state (the clock plan, the PIO
instruction memory's map); they own no memory and nothing outlives them. A `pio::block`
does not know what another `pio::block` over the same PIO loaded: one owner per block.

## Bounded waits
Every register poll (a reset's RESET_DONE, the glitchless muxes' SELECTED, a generator's
ENABLED, the XOSC's STABLE and COUNT, a PLL's LOCK, the tick generator's RUNNING) gives up
after `max_polls` reads with an error. The PIO FIFO calls never wait: `put` on a full and
`get` on an empty FIFO return false. An SPI transfer gives up (`timeout`) after
`max_polls` status reads without progress; the SPI slave's calls never wait. An I2C
transaction gives up after `max_polls` reads without progress; its abort and its disable
are bounded the same way, and the bus recovery waits at most twenty half periods for SCL
at each step and clocks at most nine pulses. A DMA abort and an error clear poll at most
`max_polls` times; a running DMA channel and an SPI exchange are polled by the caller,
whose deadline ends them (`abort`, `abort_exchange`).

## Known hazards
- XIN changes while the ROSC runs the chip: `switch_reference`'s `change_xin` runs with
  clk_sys, clk_ref and clk_peri on the ROSC (about 11 MHz, uncalibrated) and clk_usb and
  clk_adc stopped. A UART or SPI transfer in flight then runs at the wrong rate: the
  caller quiesces them first.
- RP2350-E9 (erratum): a pad's input with the pull-down enabled can latch high; `input`
  and `release` default to the pull-down. The HAT's inputs are driven or pulled up
  externally; a floating input is not supported.
- The edge capture's count is 32 bits of two-cycle units: it wraps every 2^33 clk_sys
  cycles (57 s at 150 MHz). `resolve` is right while captures are read within that time
  of their edge.
- A full RX FIFO drops an edge capture (PUSH NOBLOCK keeps the timebase running);
  `take_flags(sm).rx_stall` reports it.

## Allocation
None.

## Not supported
- DMA: interrupts (INTE0..3 and INTS), the pacing timers, the CRC sniffer, the security
  configuration, aliases 1 to 3, byte swap, decrementing addresses, MODE endless; the
  UART and I2C DREQs are numbered but not used by those drivers.
- UART: what `arm::pl011` leaves out (hardware flow control, DMA, formats other than
  8N1); `uart_switch` is called before the receiver's power changes, not after.
- I2C: 10-bit addresses, the slave mode, high speed (3.4 MHz), general call and START
  byte, interrupts and DMA (the master polls); a transaction with both halves empty.
- SPI: frames other than 8 bits, the TI and Microwire formats, the SSP's own CSn, the
  slave by DMA, and interrupts (the master polls; the slave's caller polls `get`).
- PIO: MOV to and from the RX FIFO (FJOIN_RX_PUT/GET), the PREV/NEXT IRQ index modes,
  OUT_STICKY and inline OUT enables, and the PIO interrupt lines beyond the raw flags
  are not driven by the drivers (the model counts their use as `unsupported`).
- Clocks: the ROSC's frequency control, the LPOSC, clk_hstx, the frequency counter, the
  resus, dormant and sleep; clock dividers other than 1; GPIN inputs.
- GPIO: the QSPI bank, the processor 1 and dormant-wake interrupt sets, overrides other
  than the defaults.

## Verification
Register models in `tests/` written from the datasheet, behind a bus with the atomic
aliases (`model_bus.hpp`):
- `clocks_model.hpp`: the clock tree with its glitch rules (8.1.3.2: an aux mux changed
  while its clock runs from it, a glitchless mux moved onto a source that is not ready,
  a PLL changed under a running clock, XIN changed under the XOSC's users), PLL lock
  after a number of reads, the XOSC's STABLE and COUNT, the resets. `clocks_test.cpp`:
  the PLL limits; start from the boot state; the TCXO to OCXO switch both ways with no
  glitch, everything checked on the ROSC inside `change_xin`; a dead OCXO found by the
  counter, then recovery on the TCXO; a PLL that never locks; a stuck mux; a bad plan
  refused before any write.
- `models.hpp`: the timer (a count that moves on each read, carries between the reads,
  alarms matching on equality, ARMED, INTR) and GPIO (the isolation latch, SIO with its
  set/clear/XOR registers, the pads, edges and levels latched into INTR, contention and
  every pin transition logged). `timer_gpio_test.cpp`.
- `pio_model.hpp`: a PIO block that executes instructions cycle by cycle (all nine
  instructions, delay and side-set, wrap, FIFOs and joins, autopush and autopull as
  11.5.4's pseudocode, the fractional divider, two-cycle input synchronisers and their
  bypass, the output priority, forced and EXEC'd instructions with their stall).
  `pio_test.cpp`: the encoder against hand-encoded words and the datasheet's pioasm
  output; the driver; the edge capture for an edge at each phase, a pulse train, a pin
  high at the start, X wrapping in each loop, a full FIFO; the divider's period and high
  time to the cycle; the placer's moves by +7 and -5 cycles for exactly one period; a
  capture and a divider started together reading one count.
- `spi_model.hpp`: a PL022 whose frames take time (status reads), devices on chip
  selects that check the mode and rate of every frame, the CPU taken away mid-transfer,
  a stuck shifter, a lost reply, the block reset through RESETS; misuse counted
  (configuration written while enabled, a full or empty FIFO touched, a frame with no
  device selected, a select changed while busy, an overrun). `spi_test.cpp`: the rate
  search against brute force; write-then-read framing; three devices of different modes
  and rates; 32 + 32 bytes with the CPU away at several points and no overrun; bad
  requests touching nothing; timeout with nothing left queued, and recovery; a clock
  change; the GPIO chip selects; the slave in both directions with underrun and overrun.
- `i2c_model.hpp`: a DW_apb_i2c master and its bus: commands that take time, register
  devices (the TMP117's 16-bit registers, the Si5340's 8-bit ones), NAKs of the address
  and of data, clock stretching, another master winning arbitration, a device holding
  SDA until clocked, SCL held low (ABORT never ends, the block never disables), the
  abort rules of 12.2.10.4 (TX FIFO flushed and held until IC_CLR_TX_ABRT), the recovery
  lines; misuse counted (configuration written while enabled, commands lost, RX FIFO
  under- and overflow). `i2c_test.cpp`: the counts across clocks and modes; reads from
  each TMP117 and the Si5340; 100 bytes with the bus running ahead of the CPU and no
  overflow; each NAK with a STOP and the bus working after; stretching within and past
  the bound; arbitration loss; SDA freed in five pulses, or not in nine; SCL held low
  idle and mid-transfer. `timer_gpio_test.cpp` checks `gpio_i2c_lines` (open drain:
  only ever pulled low).
- `uart_test.cpp` uses `hal/arm`'s PL011 model (`hal/arm/tests/pl011_model.hpp`, the
  r1p5's 32-entry FIFOs): the divisors from clk_peri, both ports moving bytes to their
  peers, a rate refused; the pins; the switch's rules against the GPIO model, the order
  of TX and UART_SEL changes read from the model's pin transition log.
- `dma_model.hpp`: 16 channels moving data in steps (each register read), SRAM, the
  SPI and PIO models reached through ports and paced by their FIFO levels, HIGH_PRIORITY
  served first, bus errors that halt without chaining, MODE trigger-self, rings, the
  abort with RP2350-E5's behaviours (the last writer's CHAIN_TO firing as its abort
  ends; a trigger in the abort's last step completing empty) and BUSY dropping before
  CHAN_ABORT clears; misuse counted (a running channel reprogrammed, a restart during an
  abort, unaligned transfers). `dma_test.cpp`: a copy; refused configs touching
  nothing; a busy channel; chaining and a multi-channel trigger; read and write errors
  and their clearing; an abort of a stalled channel that had written, with no chain
  firing and an immediate restart that transfers; an abort that never ends; an SPI
  frame to a TDC by DMA, 64 bytes with a slow shifter and no overrun, an exchange past
  its deadline with nothing going out later, a DMA error in an exchange; the edge
  captures streamed into an eight-word ring through many wraps, each 300 cycles after
  the last, the FIFO kept empty; a lapped consumer told and resynced; bad rings.
  The ring's period being a multiple of its size (positions kept across the count's
  reload every 2^28 words) is a static_assert: the model cannot run that far.

Mutations killed (`tools/mutate.py`): clk_sys left on the PLL while XIN changes; no wait
for PLL lock; clk_usb and clk_adc left running; clk_sys's aux mux changed after its
glitchless mux selects it; post dividers left off; the timer's carry check removed; the
alarm compared unsigned across the wrap; a stale alarm interrupt not cleared at arm; a
GPIO level written after the output enable; the isolation latch opened before the
function; a stale edge not cleared when enabling an interrupt; the edge capture's
wait-for-low pair without a decrement, its capture path one decrement short, an edge in
the wrap pair missed, a blocking PUSH; the divider's period off by one; the placer's
blocking PULL; JMPs not relocated; overlapping loads; `put` into a full FIFO; a running
state machine reconfigured; optional side-set without its enable bit; SPI: nine frames
in flight; write replies kept as read data; divider and mode written while enabled;
stale words not drained; the transfer's poll bound removed (the stuck-shifter test
hangs); a chip select past the last; mode and rate
never changed; MS set while enabled; chip selects starting asserted; a lost reply
reported as a timeout; no block reset on a timeout. I2C: each abort source mapped to
another error; the lines not checked after an arbitration loss; reads outstanding not
bounded by the RX FIFO; no STOP on the last command; TAR written without disabling; no
ABORT on no progress; no block reset when ABORT cannot finish; eight recovery pulses;
pulses past SDA's release; no STOP after recovery; the SCL wait unbounded; an idle bus
clocked; the speed mode; disable not waiting for IC_EN; LCNT and HCNT minimums; the
recovery pins' output enable inverted or their pads output-disabled. UART: TX driven
before UART_SEL falls; the receiver given to an unpowered Pi path; power off not taking
the receiver back; RX or TX not released; the RX pad's output left enabled. DMA: CHAIN_TO
left in place at an abort (RP2350-E5); CHAN_ABORT not polled clear; the abort's poll
unbounded (the test hangs); INTR not cleared after an abort or at a start; a restart
allowed with an error uncleared, or an abort not clearing it; `arm` triggering; a zero
count, an unaligned ring or a bad ring sequence accepted; the overrun check; the FIFO
read address incremented; the ring not restarting itself; HIGH_PRIORITY not set; the SPI
exchange's RX channel not started, its DMA requests left on, no block reset at its
abort, a transfer allowed during it, a TX channel error missed. Not killed, and why: EN
cleared at an abort (CHAIN_TO pointed at itself already stops E5's chain; EN is kept
cleared as the erratum's workaround says); the TX order of UART_SEL rising (only one of
the two orders is a single-site mutation; the test checks both).

## Benchmarks
`benchmarks/rp2350_bench.cpp` times the 64-bit timer read, a GPIO write and an edge
capture's conversion over a bus that answers at once. Not yet measured: the machine was
shared and loaded while this landed; numbers go here at the first quiet run.
