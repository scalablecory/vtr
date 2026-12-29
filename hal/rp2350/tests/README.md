# rp2350 tests

The evidence behind the README's Verification section. The mutation specs are in
`mutations.json`; rerun them with `tools/mutate.py --spec hal/rp2350/tests/mutations.json`.

Every block is tested against a register model written from the datasheet, in
`hal/rp2350/include/vtr/rp2350/testing/`, behind a bus with the atomic set/clear/XOR
aliases (`model_bus.hpp`).

## rp2350_clocks_test

`clocks_model.hpp` models the clock tree with its glitch rules (8.1.3.2: an aux mux
changed while its clock runs from it, a glitchless mux moved onto a source that is not
ready, a PLL changed under a running clock, XIN changed under the XOSC's users), PLL lock
after a number of reads, the XOSC's STABLE and COUNT, and the resets. The ROSC can be
stopped. When clk_sys loses its source, the model moves it to clk_ref if the rescue of
8.1.5 is on, and else counts a chip that stands still.

`clocks_test.cpp` covers the PLL limits; start from the boot state; the TCXO to OCXO
switch both ways with no glitch, everything checked on the ROSC inside `change_xin`; a
dead OCXO found by the counter, then recovery on the TCXO; a PLL that never locks; a stuck
mux; a bad plan refused before any write; a start after a program that stopped the ROSC,
that lost the PLL under clk_sys and was rescued, or that divided clk_peri; a ROSC that
does not start.

## rp2350_timer_gpio_test

`models.hpp` models the timer (a count that moves on each read, carries between the
reads, alarms matching on equality, ARMED, INTR) and GPIO (the isolation latch, SIO with
its set/clear/XOR registers, the pads, edges and levels latched into INTR, contention and
every pin transition logged). `timer_gpio_test.cpp` also checks `gpio_i2c_lines` (open
drain: only ever pulled low).

## rp2350_usb_device_test

`usb_device_model.hpp` is the USB controller as a device: registers, the 4 kB of memory and
its end of a cable (`vtr/usb_device/testing/wire.hpp`), with the processor at 150 MHz and the
controller at 48. Each access of the program lets cycles pass on the wire. It complains
about what the data sheet forbids: the available bit in one write with the rest or too soon
after it, a buffer changed while the controller has it, an alias of the memory.

`rp2350_usb_device_test.cpp` first drives the model by hand with the data sheet's numbers,
and plants the faults. Then the driver, with the portable device and its text, meets a
host that the test moves: at 200 moments of the program with the open points below
changed, with each packet lost once in three ways, and with a program that sleeps until
the interrupt line is up. One case has a host that goes on by itself, also while the
program is in the middle of a call that an interrupt handler holds up: two meetings, the
settings of the line read back, a halt, typed text, and a reset of the bus over a packet
that lies ready, with 60 seeds. The driver alone is swept over 1,200 single cycles around
a second setup packet, a halt, the end of a halt, and a packet that is taken back.

No chip has run this driver. What it assumes, since the data sheet (12.7, release 9) does not
say it or says two things:

| Point | What the driver does | If it is otherwise | Knob of the model |
|---|---|---|---|
| When a flag comes after its buffer or packet | waits for it, bounded, before it drops it | an old event would be told for a new packet | `flag_ticks`, `setup_ticks` |
| How long after a buffer's flag its control is written back: 12.7.3.8.2 gives the order alone | looks until the chip has written it, `settle_polls` times at most | a wrong length, or the next packet's control overwritten | `control_ticks` |
| A setup packet that comes while the last one is read | clears the flag, reads twice, looks again | a request mixed from two | `setup_ticks` |
| Whether a bus reset clears `ADDR_ENDP` | writes 0 itself | no answer at address 0 | `reset_clears_address` |
| Whether a write clears `SUSPENDED`'s interrupt: the text says so, the table says read only | tries it once, and switches that interrupt off when it stays | the processor would never sleep | `suspend_sticks` |
| How long an abort takes, and whether it ends | `abort_polls` looks at most | a buffer changed under the controller | `abort_ticks`, `abort_never_ends` |
| Whether `EP_ABORT_DONE` comes for an abort that was given up | clears it before each abort | the next abort would seem done at once | `abort_done_stays` |
| Whether an abort stops an OUT packet that is arriving | reads the buffer's control afterwards | data lost or taken twice | `abort_stops_data` |
| Whether a repeated OUT packet is acknowledged while a buffer is out | relies on it | after a lost ACK the host gives the packet up | `acknowledges_repeats` |
| That the pins are quiet until `MAIN_CTRL` ends their isolation | writes it last | a host sees a device for a moment | none: seen on a board alone |

## rp2350_pio_test

`pio_model.hpp` is a PIO block that executes instructions cycle by cycle: all nine
instructions, delay and side-set, wrap, FIFOs and joins, autopush and autopull as 11.5.4's
pseudocode, the fractional divider, two-cycle input synchronisers and their bypass, the
output priority, forced and EXEC'd instructions with their stall. It passes over cycles in
which nothing can happen, and a case compares that with one cycle at a time.

`pio_test.cpp` covers the encoder against hand-encoded words and the datasheet's pioasm
output; the driver; the edge capture for an edge at each phase, a pulse train, a pin
high at the start, X wrapping in each loop, a full FIFO; the divider's period and high
time to the cycle; the placer's moves by +7 and -5 cycles for exactly one period; a
capture and a divider started together reading one count; FIFOs thrown away; the flags'
interrupt line.

## rp2350_spi_test

`spi_model.hpp` is a PL022 whose frames take time (status reads), with devices on chip
selects that check the mode and rate of every frame, the CPU taken away mid-transfer, a
stuck shifter, a lost reply, and the block reset through RESETS. Misuse is counted:
configuration written while enabled, a full or empty FIFO touched, a frame with no device
selected, a select changed while busy, an overrun.

`spi_test.cpp` covers the rate search against brute force; write-then-read framing;
three devices of different modes and rates; 32 + 32 bytes with the CPU away at several
points and no overrun; bad requests touching nothing; timeout within its bound, with
nothing left queued, and recovery; a byte left in the FIFO by somebody else; a clock
change; the GPIO chip selects; the slave in both directions with underrun and overrun.

## rp2350_i2c_test

`i2c_model.hpp` is a DW_apb_i2c master and its bus: commands that take time, register
devices (the TMP117's 16-bit registers, the Si5340's 8-bit ones), NAKs of the address and
of data, clock stretching, another master winning arbitration, a device holding SDA until
clocked, SCL held low (ABORT never ends, the block never disables), the abort rules of
12.2.10.4 (TX FIFO flushed and held until IC_CLR_TX_ABRT), and the recovery lines.
Misuse is counted: configuration written while enabled, commands lost, RX FIFO under-
and overflow.

`i2c_test.cpp` covers the counts across clocks and modes; reads from each TMP117 and the
Si5340; 100 bytes with the bus running ahead of the CPU and no overflow; each NAK with a
STOP and the bus working after; stretching within and past the bound; arbitration loss;
SDA freed in five pulses, or not in nine; SCL held low idle and mid-transfer.

## rp2350_uart_test

Uses `hal/arm`'s PL011 model (`vtr/arm/testing/pl011_model.hpp`, the r1p5's 32-entry
FIFOs): the divisors from clk_peri, both ports moving bytes to their peers, a rate
refused; the pins; the switch's rules against the GPIO model, the order of TX and
UART_SEL changes read from the model's pin transition log.

## rp2350_dma_test

`dma_model.hpp` has 16 channels moving data in steps (each register read), SRAM, the SPI
and PIO models reached through ports and paced by their FIFO levels, HIGH_PRIORITY
served first, bus errors that halt without chaining, MODE trigger-self, rings, the abort
with RP2350-E5's behaviours (the last writer's CHAIN_TO firing as its abort ends; a
trigger in the abort's last step completing empty) and BUSY dropping before CHAN_ABORT
clears. Misuse is counted: a running channel reprogrammed, a restart during an abort,
unaligned transfers. A test's own memory has a place on its bus (`address_of`), so a
sanitizer sees a channel read what is gone.

`dma_test.cpp` covers a copy; refused configs touching nothing; a busy channel; chaining
and a multi-channel trigger; read and write errors and their clearing; an abort of a
stalled channel that had written, with no chain firing and an immediate restart that
transfers; an abort that never ends; a channel disarmed at rest, at each step of a run and
while it is stuck; the interrupt line; a channel that another one loads with memory, or
with nothing; the offsets and request numbers that the driver and the model share, against
the data sheet's; an SPI frame to a TDC by DMA, 64 bytes with a slow shifter and no
overrun, an exchange past its deadline with nothing going out later, a DMA error in an
exchange, an open during one refused; the edge captures streamed into an eight-word ring
through many wraps, each 300 cycles after the last, the FIFO kept empty; a lapped consumer
told and resynced; bad rings.

The ring's period being a multiple of its size (positions kept across the count's reload
every 2^28 words) is a static_assert: the model cannot run that far.

## rp2350_tasks_test

What a task awaits, over the models above. `gpio_bank`: the `gpio` contract suite with
pins known when it is compiled and pins chosen at run time; the level an output starts at,
and that its wire moves once at most; each pull; a claim, and what a pin does when it is
given back; the edges of two pins in one register, each with its kind; an edge from
before; edges and a level on one pin; a wait for low that begins while one for high ends;
an interrupt that the program enabled by itself; no register read while nobody waits.
`timer_clock`: the clock contract, its rate over years, a delay's length. The masters
under `i2c::immediate` and `spi::immediate`: a register read and written, a command, a bus
that is not open, a clock that the chip or the block cannot do, nobody at the address, SDA
held low, a stuck shifter.

## rp2350_pwm_test

`pwm_model.hpp` counts every slice in clk_sys cycles: TOP and CC taken over at a wrap, or
at once in a stopped slice (an assumption, see the README's Known hazards), the integer
divider, the outputs' levels and inversion, the wrap's interrupt. It counts a pulse that
was cut (`cut`) and a mode that it does not have (`unmodelled`).

`rp2350_pwm_test.cpp` runs `pwm`'s contract suite twice, woken by the interrupt and looked
at now and then, and covers the period and duty on the pins, a servo's slow period, a duty
that begins with a period, a period or polarity that goes through the inactive level, an
output switched off, one that idles high, two outputs with one period, both changed at one
wrap, `stop()`, a channel that was moved from, the rounding of periods against its bound,
and the pins' table.

## rp2350_adc_test

`adc_model.hpp` counts in cycles of clk_adc: a conversion takes 96 and has the voltage of
its start, START_MANY has DIV's pace, the FIFO holds eight samples and loses what comes
when it is full, and an access without clk_adc is a panic that names the bus fault. A knob
stands for each assumption of `adc.hpp`: how late READY comes and goes, how long the
sensor settles, whether switching off and on revives a converter that hangs.

`rp2350_adc_test.cpp` runs `adc`'s contract suite by interrupt and polled. It covers the
registers and the temperature's formula against literals of the datasheet, the noise of a
sum, the rates that the divider reaches, a sensor attached during a series, the last
sample of a stopped capture, samples that are lost (also between the look at the FIFO and
its first word) or are past the last one asked for, a converter that is never ready, hangs
once or for good, or has no clock, tasks that end while they wait, and `stop()`.

## rp2350_watchdog_test

`watchdog_model.hpp` counts down in ticks, and notes the end and what would be reset
(PSM's WDSEL). `rp2350_watchdog_test.cpp` covers each call, times out of range, a tick
that does not start, and a watchdog that already runs.

## rp2350_i2s_test

`i2s_bench.hpp` puts the models of the PIO and the DMA on one time, in which the
processor's register accesses take cycles too, and an `i2s_ear` on the wires. The program
is called only while an interrupt line is up, so a missing interrupt is a hang that the
bench reports. The DMA model counts a trigger without a store barrier before it, a FIFO
written over, two channels on one request, a program between the steps of an abort.

`rp2350_i2s_test.cpp` numbers the frames that it writes, so a frame that is lost, heard
twice or out of place is seen. It covers the contract suite; 40 seeds of random lateness
and random lengths; a second write at 61-cycle steps around the end of the first; silence
behind a lease in whose buffer more stands; each width of a sample in seven slots; the
rates; a cancel at 397-cycle steps; `stop()` at 211-cycle steps, with the wires low and
the next start, at once too; the port destroyed; a bus error in each channel, and at a
write's first sample; a look and a cancel in every cycle around the end of a write; a bus
error just as the next write comes; a DMA whose requests or place after an abort are
wrong, that leaves half a frame, or cannot be stopped; samples that never come; memory
that answers late; a task that is gone; pins and channels that are another's. The ear is
tried on wires that the test moves by hand: a right frame, samples a bit too early, data
that moves with or after the rising edge, a short slot, and a clock that stops with a wire
high.

## Equivalent mutants

- EN cleared at a DMA abort: CHAIN_TO pointed at itself already stops RP2350-E5's chain;
  EN is kept cleared as the erratum's workaround says.
- The order of TX and UART_SEL when UART_SEL rises: only one of the two orders is a
  single-site mutation, and the test checks both.
