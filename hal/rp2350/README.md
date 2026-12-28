# rp2350

Status: experimental (0.1.1). Decisions 0025, 0038, 0098, 0243, 0278.

Names: target `vtr::rp2350`, include `<vtr/rp2350/...>`, namespace `vtr::rp2350`.

Drivers for the Raspberry Pi RP2350's peripherals, written for the GPSDO HAT (ad-hoc plan
`plan/adhoc/gpsdo-hat.md`, item F2) from the RP2350 datasheet (release 9 of 19 November
2026; section and table numbers below are that release's). Header-only templates over a
`regs` bus: `regs::mmio_bus` at the chip's addresses (`rp2350.hpp`'s `base::`), register
models (`vtr/rp2350/testing/`) in the tests. QEMU has no RP2350, so nothing here has run
on the chip: every block is tested against a model written from the datasheet, and the
Cortex-M33 build (`qemu-cortex-m`, the constrained profile's compiler) compiles each one
over the real addresses (`rp2350_target_probe`). The composition root is item F3's.
[USAGE.md](USAGE.md) shows it in use.

Examples: `examples/rp2350_tank.cpp` (a strip of lights by a PIO program, on the PIO
model), `examples/rp2350_tank_pico2.cpp` (the same for a Pico 2, compiled only),
`examples/rp2350_gate.cpp` (a servo's pulses, and what `load` refuses),
`examples/rp2350_house.cpp` (two tasks, a thermometer and a button with a lamp, on the
models of the timer, the pins and the I2C block), `examples/rp2350_house_pico2.cpp` (the
same for a Pico 2, compiled only) and `examples/rp2350_example.cpp` (the TCXO to OCXO
switch over the clock model).

Untrusted input: none (registers of the chip's own peripherals; no external data).
Footprint gate: `rp2350_footprint`.

## Files
- `vtr/rp2350/rp2350.hpp`: block base addresses (2.2), the atomic set/clear/XOR aliases
  (2.1.3) as `set_bits`/`clear_bits`/`xor_bits`, the poll bound `max_polls`, and
  `resets<B>` (7.5: `release` polls RESET_DONE, `hold`, `cycle`).
- `vtr/rp2350/clocks.hpp`: the XOSC (8.2), PLL_SYS and PLL_USB (8.6) and the clock
  generators (8.1). `pll_output_hz` checks 8.6.3's limits (reference at least 5 MHz, VCO
  750 to 1600 MHz, FBDIV 16 to 320, post dividers 1 to 7, the output's maximum);
  `checked_plan<...>()` refuses a plan outside them at compile time. `plan_12mhz` (the
  TCXO) and `plan_10mhz` (the OCXO) both give clk_sys 150 MHz and clk_usb 48 MHz.
  `clocks<B>::start(plan)` brings the tree up from the boot ROM's state or from an earlier
  program's: each clock is moved only to one that runs, over the ROSC, which it starts;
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
- `vtr/rp2350/gpio_bank.hpp`: `gpio_bank<B>`, the pins as the `gpio` library's concepts
  have them: taken once, waited for by their edges or a level, over `gpio`'s registers.
- `vtr/rp2350/timer_clock.hpp`: `timer_clock<B>`, a timer as a `time::clock` and as the
  delay that `i2c_master` takes.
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
  `take_overrun`. The bodies are in `detail/spi_impl.hpp`. `clock_hz` and `chip_selects`
  tell `spi::immediate` what it can bind.
- `vtr/rp2350/i2c.hpp`: I2C0/I2C1, DW_apb_i2c (12.2), master with 7-bit addresses
  (the HAT's three TMP117s and the Si5340 on I2C1). The register map, `i2c_timing_for`
  and the `i2c_lines` concept are `hal/designware`'s (`vtr/designware/i2c_bus.hpp`,
  decision 0098), named here as `rp2350::` too. `i2c_timing_for` gives the SCL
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
  arbitration loss, an abort and a block reset. `gpio_i2c_lines` are the pins for it.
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
  CHAN_ABORT written and polled clear, then BUSY, then INTR cleared. `disarm` lets a short
  sequence end and starts no other, and `enable_interrupt` gives a channel's end to the
  processor's line DMA_IRQ_0. DREQ numbers
  (Table 1254) are in `dreq::`. `fifo_ring` streams a peripheral FIFO into a ring of
  2^n words for ever (MODE trigger-self, the write address wrapping): the PIO edge
  captures. The consumer takes words in order from `pending` and is told `overrun` when
  the captures lapped it. `spi_master::start_exchange`, `poll_exchange` and
  `abort_exchange` move a full-duplex SPI frame by two channels paced by the SSP's TX
  and RX requests, the chip select held across it; an aborted exchange resets the SSP so
  nothing queued goes out later. `open` during an exchange is refused (false) and touches
  nothing.
- `vtr/rp2350/i2s.hpp`: `i2s_transmitter<B, Addresses>`, sound for an I2S amplifier: an
  `i2s` controller that plays, over one PIO state machine and two DMA channels (bodies in
  `detail/i2s_impl.hpp`). Writes that wait follow each other bit by bit without the
  processor. After the last one the clocks go on with zeros, so a late program is heard as
  silence; no channel reads past a lease. The write that came too late has
  `discontinuity`, and `gaps()` counts it.
- `vtr/rp2350/i2s_program.hpp`: its PIO program for a slot and a sample width, and
  `i2s_clock_for`: the divider for a rate, or nothing when it would be more than 500
  millionths off. From 150 MHz, 48 kHz is exact and 44.1 kHz is 41 millionths too slow.
  No edge of the bit clock is more than one processor cycle from its place.
- `vtr/rp2350/pwm.hpp`: `pwm_slice<B>`, one counter of the PWM block (12.5) as `pwm`'s
  controller with two outputs, whose waveforms a task awaits. A new duty begins with a
  period, so no pulse is cut; a new period or polarity goes through the inactive level.
  The outputs have one period: another one is `unsupported` while the other output is
  enabled. It raises its interrupt only while an apply waits for a wrap.
- `vtr/rp2350/adc.hpp`: `adc_block`, the converter (12.4) as `adc`'s controller: four
  inputs and the chip's temperature sensor (bodies in `detail/adc_impl.hpp`). A read holds
  the core for its conversion; a capture paces itself, and its FIFO raises the interrupt.
  Requests are served in the order in which they came.
- `vtr/rp2350/watchdog.hpp`: `watchdog<B>` (12.9), a countdown that starts the whole chip
  anew but for its oscillators. `prepare` sets its tick and stops one that already runs,
  `start` begins the count again, `started_the_chip` says whether it was the cause. Its
  count comes from the crystal, and stops with it.
- `vtr/rp2350/usb_device.hpp`: `usb_controller<Registers, Memory>`, the USB controller as a
  device (12.7), which `usb-device`'s `device` drives (bodies in
  `detail/usb_device_impl.hpp`). Full speed, one buffer for each direction of an endpoint,
  polled; its interrupt only ends the processor's sleep.
- `vtr/rp2350/earlier_program.hpp`: `end_earlier_program`, for a start-up. A debugger's
  restart resets the processor alone, so it stops the second core, the watchdog and every
  block but the flash's and the clocks', and lets every clock run again. Pins that a reset
  has frozen go to the levels that it is given (`pin_levels`); the others are let go.
- `vtr/rp2350/testing/`: the register models, for this library's tests, for a program's
  own and for a board's twin: `testing/clocks_model.hpp` (its longer bodies in
  `testing/detail/clocks_model_impl.hpp`), `testing/models.hpp` (the timer and the GPIO,
  with `testing/gpio_bus.hpp`'s driver over it), `testing/pio_model.hpp` (bodies in
  `testing/detail/pio_model_impl.hpp`), `testing/spi_model.hpp`, `testing/i2c_model.hpp`,
  `testing/dma_model.hpp` (bodies in `testing/detail/dma_model_impl.hpp`),
  `testing/pwm_model.hpp`, `testing/adc_model.hpp`, `testing/watchdog_model.hpp`,
  `testing/i2s_ear.hpp` (what an amplifier hears on the three wires of I2S),
  `testing/usb_device_model.hpp` (the USB controller at the end of a simulated cable;
  bodies in `testing/detail/usb_device_model_impl.hpp`), `testing/ticks_model.hpp` (the
  tick generators, which `pico2`'s simulated board uses), and `testing/model_bus.hpp`, the
  bus with the atomic aliases under all of the others.
- `tests/dma_model.hpp`: only includes the DMA model, for an old path.

## Ownership, cancellation, allocation
Nothing here allocates. The drivers hold their bus handles and a few words of state (the
clock plan, the PIO instruction memory's map); they own no memory and nothing outlives
them. A `pio::block` does not know what another `pio::block` over the same PIO loaded: one
owner per block. In the same way a `gpio_bank` knows only the pins that it gave out: one
bank in a program. A pin that is destroyed drives nothing and keeps its pull, and who
waits for it ends `disarmed`; the bank outlives its pins. An `i2s_transmitter` owns the
lease of each write until the DMA has read it, also when the task that waits is gone; a
cancel ends a write with a whole frame, and `stop()` or the port's end aborts the DMA before
it returns.

## Limits and frames
Every register poll (a reset's RESET_DONE, the glitchless muxes' SELECTED, a generator's
ENABLED, the ROSC's STABLE, the XOSC's STABLE and COUNT, a PLL's LOCK, the tick
generator's RUNNING) gives up after `max_polls` reads with an error. The PIO FIFO calls
never wait: `put` on a full and `get` on an empty FIFO return false. An SPI transfer gives
up (`timeout`) after `max_polls` status reads without progress; the SPI slave's calls
never wait. An I2C transaction gives up after `max_polls` reads without progress; its
abort and its disable are bounded the same way, and the bus recovery waits at most twenty
half periods for SCL at each step and clocks at most nine pulses. A DMA abort and an error
clear poll at most `max_polls` times; a running DMA channel and an SPI exchange are polled
by the caller, whose deadline ends them (`abort`, `abort_exchange`). `gpio_bank::poll()`
reads one register for each eight pins of which one is waited for, and none otherwise.
Under `i2c::immediate` and `spi::immediate` a transaction holds the core until it is done.
An `apply` of `pwm_slice` waits for a wrap without a limit: the counter runs from the
processor's own clock. A watchdog counts up to 16.7 seconds. The converter's start and
each conversion have a bound, and a capture waits for the time of 16 samples and `slack`
until the next one comes; after that the request ends as `timeout`.

## Known hazards
- XIN changes while the ROSC runs the chip: `switch_reference`'s `change_xin` runs with
  clk_sys, clk_ref and clk_peri on the ROSC (about 11 MHz, uncalibrated) and clk_usb and
  clk_adc stopped. A UART or SPI transfer in flight then runs at the wrong rate: the
  caller quiesces them first.
- RP2350-E9 (erratum): a pad's input with the pull-down enabled can latch high; `input`
  and `release` default to the pull-down. The HAT's inputs are driven or pulled up
  externally; a floating input is not supported. `gpio_bank::take_input` keeps the pin's
  pull, which is down after a reset, unless it is given one: take a button with
  `gpio::pull::up`.
- The edge capture's count is 32 bits of two-cycle units: it wraps every 2^33 clk_sys
  cycles (57 s at 150 MHz). `resolve` is right while captures are read within that time
  of their edge.
- An access to the converter while clk_adc stands still ends in a bus fault after 65,535
  cycles (2.1.4). No driver can turn that into an error: run the clock before `start()`.
- `adc_block` assumes what the datasheet leaves open: how soon the converter is ready, how
  long the sensor settles, that switching it off and on revives one that hangs. The table
  is in the header.
- A PWM output goes on when the program stands still or has panicked: use the watchdog
  where that does harm.
- `pwm_slice` assumes that TOP and CC, written while the slice is stopped, are in effect
  when it starts. The datasheet does not say so. If a chip kept the old values, the first
  period after a stop would be the one of before.
- `i2s_transmitter` assumes two things of a DMA channel after an abort, on which the
  datasheet has no word: that its next start counts the FIFO's requests anew (measured for
  [each start](https://www.linusakesson.net/programming/rp2350/dreq.php) on one chip, but
  not after an abort), and that READ_ADDR counts the samples that have arrived. If one is
  wrong, samples are lost or heard twice after a cancel. The driver then clears the FIFO
  and says `fault` or a gap: the sides are not exchanged for good, and no write waits for
  ever.
- A DMA channel that does not stop is a panic of `i2s_transmitter`: the chip may still
  read the memory that would go back.
- An I2S sound that ends anywhere but near zero clicks, and so does one that is stopped in
  the middle: the program fades it out first. The wires do not click by themselves.
- `usb_controller` assumes what the datasheet leaves open about its flags, aborts and
  resets; `tests/README.md` has the table. A host that misses the ACK of a control
  transfer's last packet gives that request up, since the controller does not acknowledge
  a repeated one.
- A full RX FIFO drops an edge capture (PUSH NOBLOCK keeps the timebase running);
  `take_flags(sm).rx_stall` reports it.

## Not supported
- I2S: recording, being the target of somebody else's clock, one channel or more than two,
  and formats other than I2S's own.
- DMA: interrupt lines 1 to 3, the pacing timers, the CRC sniffer, the security
  configuration, aliases 1 and 2, byte swap, decrementing addresses, MODE endless; the
  UART and I2C DREQs are numbered but not used by those drivers.
- USB: the host's side, double buffers, isochronous endpoints, low speed, remote wake-up.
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
  resus (which `start` switches off), dormant and sleep; clock dividers other than 1; GPIN
  inputs.
- GPIO: the QSPI bank, the processor 1 and dormant-wake interrupt sets, overrides other
  than the defaults. In `gpio_bank`: `pin_mux` and `pad_control` (they are `gpio`'s).
- PWM: phase-correct counting, counting the edges of a pin, the divider's sixteenths,
  slices 8 to 11, PWM's DMA requests and its second interrupt line.
- ADC: round robin over several inputs, 8-bit samples, DMA, and the four further inputs of
  the larger package.
- Watchdog: its scratch registers, a reset of single blocks (RESETS' WDSEL), and a choice
  of what pauses it: a debugger that holds core 0 or uses JTAG does, one at core 1 does
  not.
- An object for a board, which is [pico2](../pico2/README.md)'s: a program names the
  addresses, the reset bits and the clocks itself.

## Verification
Nothing has run on the chip (QEMU has no RP2350): each block is tested against a register
model in `vtr/rp2350/testing/` written from the datasheet, behind a bus with the atomic aliases.
- `rp2350_clocks_test`: the clock tree's glitch rules (8.1.3.2), start from the boot
  state, the TCXO and OCXO switches, a dead OCXO, a PLL that never locks, a stuck mux,
  and a start after a program that stopped the ROSC, the PLL of clk_sys or clk_peri.
- `rp2350_timer_gpio_test`: the carry-safe count, alarms across the wrap, the isolation
  latch and output ordering, interrupts, the open-drain I2C recovery lines.
- `rp2350_pio_test`: a cycle-by-cycle PIO model running the encoder's output, the edge
  capture, the PPS divider and placer to the cycle.
- `rp2350_spi_test`, `rp2350_i2c_test`, `rp2350_uart_test`: frames that take time, misuse
  counted, timeouts, NAKs, arbitration, bus recovery, the receiver switch's pin order.
- `rp2350_dma_test` (26 cases): chaining, bus errors, aborts with RP2350-E5, SPI exchanges
  by DMA, the edge-capture ring, the datasheet's numbers.
- `rp2350_i2s_test` (26 cases): the `i2s` contract suite over the models of the PIO and
  the DMA, and what an ear on the wires hears, bit by bit: over random lateness, each
  width and rate, cancels, stops and bus errors at any moment, and a DMA that does not do
  as assumed.
- `rp2350_tasks_test`: `gpio_bank` through the `gpio` contract suite, `timer_clock`, and
  the two masters under `i2c::immediate` and `spi::immediate`.
- `rp2350_pwm_test` (17 cases): `pwm`'s contract suite with and without the interrupt,
  each period and duty on the pins, that no pulse is cut, two outputs of one counter.
- `rp2350_adc_test` (22 cases): `adc`'s contract suite by interrupt and polled, the
  registers and the formula as the datasheet has them, rates, lost samples, a converter
  that never gets ready, hangs, or has no clock, and tasks that end while they wait.
- `rp2350_watchdog_test` (7 cases): the end of the count, what it resets, a tick that does
  not start, one that an earlier program left running.
- `rp2350_usb_device_test` (27 cases): a host meets the device and reads its text, at each
  moment of the program, with each packet lost, and with each open point of the datasheet
  both ways; a host that goes on while the program is inside a call; a second request, one
  that arrives during a call for the first, a halt and a packet taken back, cycle by
  cycle.
- `rp2350_usb_host_test` (1 case): `usb`'s host enumerates the device and reads its text.
- `rp2350_target_probe` compiles every block for the Cortex-M33 over the real addresses.
The models and cases are in `tests/README.md`; the mutation specs in `tests/mutations.json`.

## Benchmarks
`benchmarks/rp2350_bench.cpp` times the 64-bit timer read, a GPIO write and an edge
capture's conversion over a bus that answers at once: 0.2, 0.0 and 1.8 ns, the first
two below what the harness resolves (the compiler folds them). 2026-12-16, Intel Core
i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), linux-clang (clang 20, optimized),
under the measurement lock on a quiet machine (1-minute load 0.99 to 1.14, no other
work), `tools/bench/collect.py --runs 5 rp2350_bench`, fastest median of five.
