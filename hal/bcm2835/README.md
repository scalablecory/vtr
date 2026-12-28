# bcm2835

Status: experimental (0.1.0). Decisions 0025, 0050.
Names: target `vtr::bcm2835`, include `<vtr/bcm2835/...>`, namespace `vtr::bcm2835`.

Drivers for the BCM2835-family peripherals the Raspberry Pi 3 (BCM2837) and, where the
block is unchanged, the Pi 4 (BCM2711) share. Header-only templates over a
`regs::block` bus: `regs::mmio_bus` on a board, `regs::sim_space` in the tests. Every
address, interrupt and clock comes from the device tree (the platform translates the
nodes' `reg` through the bus ranges); nothing here knows a board. [USAGE.md](USAGE.md)
shows it in use.

- The interrupt controllers: the BCM2835's (GPU banks and their shortcuts, as Linux's
  irq-bcm2835 walks them) and the BCM2836 per-core one.
- The 1 MHz system timer and its compare channels, the mini UART, the hardware RNG as
  the entropy source, and the PM block's watchdog, reset and power-off.
- The VideoCore mailbox and the firmware's property calls: board, memory, OTP, clocks,
  power domains, temperature and throttling, and a framebuffer accepted only as asked.
- GPIO (decision 0088's concepts): pins claimed at compile or run time, pin mux, pulls,
  pad groups and edge interrupts.
- The clock manager (PLL rates read, the ARM's generators programmed), the temperature
  sensor and the board revision code checked against the composition's board.
- The buses and DMA (decisions 0094, 0215), `io::event_source`s whose in-flight
  operation owns the lease: the BSC I²C masters, SPI0, SPI1 and SPI2, the pin groups,
  and the legacy DMA channels through a `machine::dma_domain`. Polled, or by interrupt
  with their last template argument.
- The PL011's bytes by DMA: a device for `hal/arm`'s `arm::pl011::port` (decision 0215).
- Clocks on pins (GP0 to GP2), the two PWM channels and the PCM block as an I²S
  controller (decision 0216).
- SDHOST, the chip's own SD controller, as an `sd::host_controller` (decision 0080) by
  programmed I/O: the card for a board whose Arasan controller (`hal/sdhci`) serves Wi-Fi.

API: `vtr/bcm2835/intc.hpp` (`armctrl`, `local_intc`), `system_timer.hpp`, `aux_uart.hpp`,
`mailbox.hpp`, `firmware.hpp` (`firmware`), `framebuffer.hpp`, `rng.hpp`, `pm.hpp`,
`gpio.hpp` (`gpio_bank`, `pads`), `cprman.hpp`, `thermal.hpp`, `revision.hpp`
(`decode_revision`, `check_board`), `bsc.hpp`, `spi0.hpp`, `aux_spi.hpp`, `pins.hpp`,
`dma.hpp` (`dma_channel`), `pl011_dma.hpp` (`pl011_dma_port`), `gpclk.hpp`
(`clock_output`), `pwm.hpp` (`pwm_block`), `pcm.hpp` (`pcm_controller`), `sdhost.hpp`
(`sdhost`), all under `vtr/bcm2835/`; each header opens with its contract.

Examples: `examples/bcm2835_mast.cpp` (the firmware's answers and the watchdog, over
models) and `examples/bcm2835_mast_pi.cpp` (the same on a Pi 3; booted by
`kernel_guides_raspi3b_qemu`, but for the watchdog).

Untrusted input: the firmware's property-channel answers (`property_buffer::find_in`), fuzzed by `bcm2835_property_fuzz`; the board revision code, the throttling word and the framebuffer's answer (`decode_revision`, `throttle_state`, `parse_framebuffer`), fuzzed by `bcm2835_firmware_fuzz`; SDHOST's status, state and command words during a transfer, fuzzed by `sdhost_status_fuzz`.
Footprint gate: `bcm2835_footprint`, `kernel_footprint`.

## Files

Every header is in `include/vtr/bcm2835/`; each driver is over a `regs` bus.

- `bcm2835.hpp`: the umbrella header.
- `aux_uart.hpp`: the auxiliary mini UART, the Pi 3's and Zero 2 W's console when
  Bluetooth holds the PL011.
- `aux_uart_receiver.hpp`: `mini_uart_receiver`, the same for `serial::port`, which gives a
  program whole lines.
- `aux_spi.hpp`: the auxiliary SPI masters SPI1 and SPI2 (decision 0088's SPI controller).
- `spi0.hpp`: the SPI0 block (decision 0088's SPI controller).
- `bsc.hpp`: the BSC I2C masters BSC0 to BSC2 (decision 0088's I2C controller).
- `bsc_lines.hpp`: `bus_lines`, the two wires of a BSC as the GPIO block sees them, for a
  controller that looks at them (decision 0243).
- `bsc_regs.hpp`: the BSC's registers and its clock divider.
- `gpio.hpp`: the GPIO block's 54 pins (decision 0088's GPIO concepts).
- `pins.hpp`: the pins each bus block reaches and their alternative functions.
- `dma.hpp`: the DMA engine's legacy channels 0 to 14, as transfers that own their leases.
- `dma_engine.hpp`: one channel's registers: start, the bounded stop, and what it moved.
- `pl011_dma.hpp`: the PL011's bytes through two DMA channels, for `arm::pl011::port`.
- `gpclk.hpp`: a general-purpose clock on a pin.
- `pwm.hpp`: the PWM block's two channels (decision 0088's PWM controller).
- `pcm.hpp`: the PCM block (decision 0088's I2S controller).
- `pcm_format.hpp`: a stream's format as the PCM block's mode and channel positions.
- `sdhost.hpp`: the SDHOST controller (decision 0080's SD host controller), its registers
  and its counters. Not in the umbrella header, which would bring in `vtr/sd`.
- `detail/gpio_impl.hpp`, `detail/bsc_impl.hpp`, `detail/dma_impl.hpp`,
  `detail/pl011_dma_impl.hpp`, `detail/pwm_impl.hpp`, `detail/pcm_impl.hpp` and
  `detail/sdhost_impl.hpp`: the bodies of those headers' functions.
- `include/vtr/bcm2835/testing/`: the register models, for this library's tests, for a
  program's own and for a board's twin:
  - `testing/models.hpp`: the interrupt controllers, system timer, mini UART, mailbox, RNG
    and power manager (bodies in `testing/detail/models_impl.hpp`).
  - `testing/firmware_model.hpp`: the VideoCore firmware behind the mailbox's model.
  - `testing/clock_models.hpp`: the clock manager and the temperature sensor.
  - `testing/gpio_model.hpp`, `testing/pwm_model.hpp`, `testing/pcm_model.hpp`,
    `testing/bsc_model.hpp`, `testing/spi0_model.hpp`, `testing/aux_spi_model.hpp`: a block
    each, with its wires.
  - `testing/dma_model.hpp`, `testing/coherence_model.hpp`: the DMA engine, and memory
    behind a cache that does not see it.
  - `testing/sdhost_model.hpp`: SDHOST with a simulated card.
  - `testing/routed_bus.hpp`: one bus type for a driver that spans two blocks.
  - `testing/bus_drive.hpp`: runs a task over a driver and its model in virtual time; a
    program that includes it links `coro`.
- `error.hpp`: the codes the drivers throw, with their descriptions.
- `intc.hpp`: the BCM2835 interrupt controller and the BCM2836 per-core local one.
- `system_timer.hpp`: the 1 MHz system timer and its four compare channels.
- `cprman.hpp`: the clock manager: the PLLs read, the per-peripheral clocks set.
- `pm.hpp`: the power-management block's watchdog, reset and power-off.
- `rng.hpp`: the hardware random-number generator, an entropy source.
- `thermal.hpp`: the on-chip temperature sensor.
- `mailbox.hpp`: the VideoCore mailbox and the firmware's property channel on it.
- `firmware.hpp`: the property channel as calls, over a request buffer the caller owns.
- `question.hpp`: one repeated question to the firmware that does not hold the core, and
  that recovers from a silence.
- `framebuffer.hpp`: a framebuffer through the property channel's framebuffer tags.
- `revision.hpp`: board and SoC detection from the board revision code.

## Ownership, cancellation, allocation
The drivers own no memory. `firmware` borrows the caller's word buffer for the property
message: it cleans the buffer to memory before the doorbell and invalidates it after the
answer, through the `Memory` policy (`phys_of`, `clean`, `invalidate`), so a non-coherent
board sees what the VideoCore wrote. On such a board the buffer must be whole 64-byte
cache lines, or every call fails with `misaligned` and sends nothing. After a call without
an answer the buffer stays the VideoCore's, which only that object knows: a program has
one `firmware` object, over a buffer that lives as long as the program. The bus address it
hands the VideoCore is the physical address plus the offset from the tree's `dma-ranges`
(`0xc0000000` on the Pi 3, uncached alias).

The bus drivers and the DMA channel hold a transfer's lease (or, for a DMA copy, both) in
its op slot from submit to completion. A transfer that is canceled or abandoned on a bus
keeps running until it ends or its bound passes; on a DMA channel the next `poll()` stops
it. Its leases are given back then (a DMA copy's destination at completion, the source
with the slot). After a cancel `next_due()` is due at once, if that `poll()` has something
to do. `dma_channel::copy` keeps the destination in the awaiter until the slot takes it,
so a refused or canceled copy returns both. The DMA channel borrows its control blocks
from the caller for its life (unmapped in the destructor). A domain map failure, or an
address past 32 bits, is `unaddressable`.

A stopped DMA channel may have writes under way. Until they have landed its memory is not
given back: `dma_channel` and `pl011_dma` are `wedged()`, keep the leases, look again by
themselves and go on when they can. Destroyed while wedged they leak the leases, so **the
pool or arena a DMA buffer comes from must live as long as the program** (a pool destroyed
with one still out panics). The control blocks may be reused, and a new driver on the
channel is refused until the writes have landed (decision 0215 item 4).

`dma_channel::init` may be called again. While a transfer is queued, running or kept for
its writes it is `in_use` and touches nothing; otherwise the channel begins anew, its
control blocks mapped once. After any other refusal the channel takes no transfer.

`clock_output` owns its pin for its life and its generator while started; `pwm_block` its
generator for its life; `pcm_controller` its generator from an open stream's first
operation to its end. None takes over a generator that already runs. A PCM buffer is
copied by `poll()`: the hardware never has its address.

`sdhost` borrows each `sd::request` from `submit()` to its completion, and copies its
bytes itself: at a bound or a cancel the request ends at once, and nothing touches its
buffer after that.

Nothing allocates. Each driver is the size of its bus (one pointer) plus its counters. A
`gpio_bank` without edges is its bus and 8 bytes of claims; with them it adds 54 latches
and the enable copies, and level waits (`Levels`) a pointer and 16 bytes more. A static
pin is two pointers, a run-time pin three.

### Errors
The constructors of `clock_output`, `pwm_block`, `pcm_controller` and `pl011_dma`, and
`clock_output`'s `start()` and `stop()`, throw; each declaration's comment lists the kinds
(`invalid_argument`, `state_conflict` or `io_failure`) and the codes of `error.hpp`. A
constructor that throws leaves nothing owned: its leases are released. After a `start()`
or `stop()` that threw, the pin is an input and either may be called again. The operations
of the bus, PWM, I²S and DMA concepts are `noexcept` and return their failures as values.
A destructor's failed stop is not reported.

`sdhost`'s `init()` throws `invalid_argument` (`bad_config`) for a core clock of 0 or one
no divisor brings down to 400 kHz; the host then does not run. A request's failure is its
status, a value (decision 0080), which `sd::card` throws: `timed_out` for no answer, no
data or a transfer that stands still; `io_failure` for a bad CRC, lost or extra words, or
a block that does not finish a command; `invalid_argument` for a request that does not fit
the block or its buffer; `canceled`; `closed` when the host does not run. The host works
on after each of them.

## Limits and frames
Every wait on a register has a bound and a counter: CPRMAN's BUSY (`cprman_max_polls`,
`clock_error::busy`, `timeouts()`), the thermal sensor's VALID (`thermal_max_polls`),
GPPUD's set-up and hold (150 reads each), the mini UART's transmit FIFO
(`aux_uart_max_polls`, a dropped byte is counted), the RNG's FIFO (`rng_max_polls`,
`timeouts()`). Characters the mini UART lost because its receive FIFO was full are not
counted one by one: `overruns()` says how often that was seen.

**A firmware call blocks the core** until the VideoCore answers, for at most `mailbox_wait`
(1 s, as long as Linux waits). That second covers the whole request: the late answer to an
earlier call (`abandoned`), room to send (`busy`) and the answer (`no_answer`). It is
measured by the clock given as `firmware`'s `Clock`; without one, by looks at the status
register taken as 100 ns each (`poll_clock`). Make these calls while the image starts,
before an executor runs, as every program here does; beside live work one would stop all of
it, and no form for that exists. A message that is no answer to the call (one left by a
boot loader, or on another channel) is dropped and counted (`foreign()`).

An answer that never comes is waited for twice: by its own call and by the next. Later
calls look for it and are refused at once (`abandoned`), so a firmware that stopped costs
two seconds, not one a call. The buffer stays the VideoCore's. A second `firmware` object
with a buffer of its own can ask meanwhile; the first then stays abandoned.

The bus drivers never spin: each transaction has a deadline (twice its time on the bus,
plus the BSC's stretch bound, plus a slack), checked at every `poll()`, and a transaction
past it is `timeout` with the block stopped and the bytes known to have moved
(`timeouts()`). A DMA transfer's bound is its length at `min_bytes_per_second` plus a
slack; at the bound or a cancel the channel is paused, the writes in flight waited out
(`dma_max_polls`, counted in `stuck_writes()`) and the channel reset; if they do not land,
see "Ownership, cancellation, allocation". With interrupts the bounds are the same: a lost
one costs the wait until `next_due()`.

PWM and PCM never spin either: each step waits by time (PWM) or for SYNC up to its bound
(PCM). `pcm_controller`'s `poll()` has a deadline of the stream's own, `service_slack()`
after `next_due()`: 979 µs for 16-bit stereo at 48 kHz, 119 µs for wider stereo at 192
kHz. `pl011_dma`'s is `service_slack()` too: 18.4 ms for a ring of 256 characters at
115200 baud.

`sdhost` never spins either. A command, and the wait for a free block, end at
`command_limit` (100 ms); a transfer in which no word moves, its last block, and a card's
busy at `wait_limit` (750 ms, above the block's own 500 ms data timeout). At a bound the
block is reset (`limits`, `resets` in its counters), which takes 40 ms of the next request.

## Known hazards
- **SDHOST's clock follows the core clock.** The block divides the core clock, and the
  driver computes the divisor once, from the `core_hz` it is given. If the firmware raises
  that clock later, the card runs above its rated speed by the same factor and the block's
  data timeout gets shorter; if it lowers it, the card is only slower. A composition must
  hold the core clock still: core_freq and core_freq_min equal in config.txt (or
  force_turbo=1), and `core_hz` read from the firmware (`firmware::clock_rate`, checked
  against `measured_clock_rate`) after that. Nothing here detects a change. The Raspberry
  Pi kernel can give the divisor to the firmware instead (its SET_SDHOST_CLOCK property),
  which then follows the core clock; this driver does not use it.
- **SDHOST is known from two programs only.** Broadcom's manual has no chapter on it: see
  "SDHOST's registers" below for which of the two says what, and what only a board can
  settle.
- QEMU's GPIO has no pulls, pads, edge or level detection or GPIO interrupts (GPLEV
  mirrors GPSET and GPCLR), and moving pins 48 to 53 reparents its SD card: edges, levels,
  pulls and pads are checked against the register model only (`gpio_model.hpp`), the
  silicon in phase 15.
- To verify on hardware: that GPEDS stays set through a write of 1 while an enabled
  detector's level holds, and clears once GPHEN and GPLEN are off (the manual's 6.1); and
  how much later than GPLEV the edge detector sees an edge. An edge that GPLEV shows
  before GPEDS does is reported twice.
- **An edge while a pin is being armed for both kinds.** `arm` reads the level, then turns
  the detectors on: an edge just before they are on goes unseen, and the next one is
  reported as `both`.
- The OTP block's registers have no public description (QEMU stubs them): the customer
  rows are read through the firmware's tag, the raw registers not at all.
- The ARM clock and power state on QEMU: SET_CLOCK_RATE echoes the request without
  changing anything, and GET_POWER_STATE and the power timing are not answered.
- Whether the shortcut interrupts also set basic_pending bits 8 and 9 on the silicon is
  not settled by the manual; `next_pending` finds them either way (the model's
  `shortcuts` mode is the reading Linux's driver implies), and phase 15 checks it.
- The bus and DMA models read the manual where it is silent; phase 15 checks each on
  silicon: the BSC's DLEN counting a byte when it is loaded (not when acknowledged), a
  NACK dropping a queued START and ending with STOP and DONE, DONE staying until written
  1, a START written while the STOP goes out taken after it; SPI0's half-clock lead and
  lag; the DMA engine's DEBUG.LITE on channels 7 to 14 and WAITING_FOR_OUTSTANDING_WRITES
  on a pause.
- **An empty SD slot may answer.** The Raspberry Pi kernel's driver says that SDHOST
  "doesn't report any errors for a disconnected interface": a response reads as 0, and
  data too if the lines are low. `sd::card` therefore takes no data command as done whose
  response does not say `tran`. With pull-ups on the card's pins the data lines read high
  and the request ends as `timed_out`; `route()` sets no pulls.
- **A canceled PWM apply can still take effect.** From its first register write an apply is
  past withdrawing: it completes with its waveform (decision 0088), and a newer apply waits
  behind it. The result tells.
- **The watchdog's tick is Linux's**: 65536 a second (`drivers/watchdog/bcm2835_wdt.c`),
  so 16.0 s at most: `watchdog_start` refuses a time above `watchdog_max` and starts
  nothing. No public document gives it, and QEMU does not count. Leave a margin between
  the keep-alive and the timeout. To verify on hardware, with whether a stop clears the
  count.
- **A target that stretches the clock can corrupt a BSC transfer.** The BCM2835's block may
  send a clock pulse that is too short when a target stretches SCL; the target can miss it
  and the bytes after it shift, with no error to report. The manual (3.1) says that
  stretching is supported. Against it: "2835 I2C interface" (22 March 2013) by G.J. van
  Loo of Broadcom, a write-up with measurements (Advamation, August 2013: only a stretch
  that begins right after a read's ACK and lasts over half a clock is safe), and Linux's
  driver, which refuses devices that must stretch. No source says whether the BCM2711 has
  it. For such a device use a lower bus rate or another controller. The register model
  stretches cleanly, so no test here shows the defect.
- **A DMA destination needs whole cache lines** when the domain is not coherent: one that
  shares its first or last 64-byte line with bytes outside its lease is refused
  (`unsupported`, `machine::owns_dma_lines`), because a CPU write to those bytes would put
  old data over what the engine wrote. A pool's buffers are whole lines when their size is
  a multiple of 64; a borrowed or offset lease may not be.
- **A BSC without its lines reads zeros from a short.** The block does not compare what it
  sends with the wire: with SDA held low every address is acknowledged and every byte is 0.
  Give `bsc` a `bus_lines` as its last argument, and it looks at both wires before each
  START and after each STOP; one that stays low for a clock's time is `bus_stuck`. A short
  that comes and goes within a transaction is not seen. To verify on hardware: that both
  wires are high again at most one clock after DONE. QEMU's pins show only what the program
  drives, so on QEMU the lines are left out.
- **A late `poll()` ends a write-then-read as `late`.** The BSC's repeated START is
  queued in the last written byte's time on the wire, so while such a transaction runs
  `poll()` must come at least once a byte: every 90 µs at 100 kHz, every 22 µs at 400 kHz
  (with interrupts, at most 45 µs and 11 µs after `next_due()`). Later, the controller
  sends STOP and START instead. A device that forgets its register pointer at a STOP would
  then answer with another register, so the transaction is `late`, and
  `missed_restarts()` goes up, which it does for no other failure. `transferred` counts
  the bytes before the START that was missed. Those were written, and what followed them,
  if it was a write too, may have been. Send the transaction again if that is safe: it is
  for a read, and for a write followed by a read only when the write does no more than set
  the register pointer. Where every device on the bus accepts STOP and START (an EEPROM
  does), `bsc_config::restart_may_become_stop_start` lets the transaction go on and
  succeed. A loop slower than the bounds above gets `late` most of the time, also when
  the START was in time and no poll saw it.
- QEMU 11's BSC ends a transfer the moment DLEN reaches 0, so every repeated START is STOP
  and START there, and a write-then-read needs `restart_may_become_stop_start`; it keeps
  TA after a NACK and does not count the NACKed byte, so a data NACK reads as the byte
  before it (at the first data byte, as nack_address). QEMU's DMA runs a whole chain at
  the CS write and has no DREQ pacing, no lite channels (DEBUG reads 0) and no pause.
- How long the RNG discards samples after `init()` is not known: Linux waits without a bound
  and names no time. `rng::read()` gives up after `rng_max_polls`, and
  `random::hardware_source` tries again. To measure on a board: the time from `init()` until
  the status register shows a word.
- What the PWM, PCM, PL011 DMA and interrupt paths assume where the manual is silent or
  its readers disagree is in decisions 0215 and 0216, "To verify on hardware". QEMU has no
  PWM and no PCM, and wires no DMA to its PL011: those three run on register models only.
- The BSC interrupts neither when a write segment's last byte leaves its FIFO nor at any
  other moment that a repeated START could be queued from, so with interrupts too it is
  queued by a timed poll (`next_due()`), and can be missed as above.

### SDHOST's registers
From Linux (`drivers/mmc/host/bcm2835.c`, v6.12, and the Raspberry Pi kernel's
`bcm2835-sdhost.c`) and QEMU 11.1.4 (`hw/sd/bcm2835_sdhost.c`), read as references. Both
have every offset; the table says who shows the behaviour the driver relies on.

| Register | Behaviour | Linux | QEMU |
|---|---|---|---|
| SDCMD | NEW starts a command and clears at its end; index, READ, WRITE, R2, none | yes | yes, at once |
| SDCMD | FAIL when the card did not answer | yes | yes |
| SDCMD | BUSYWAIT, then BUSY_IRPT at the end of busy | yes | at once |
| SDARG, SDRSP0 to 3 | the argument; the response, R2 as bits 127 to 0 | yes | yes |
| SDTOUT | the data timeout, in card clocks | yes | ignored |
| SDCDIV | clock = core / (value + 2), 11 bits | yes | ignored |
| SDHSTS | write 1 to clear; CMD_TIME_OUT | yes | yes |
| SDHSTS | CRC7, CRC16, REW_TIME_OUT, FIFO_ERROR | yes | never set |
| SDVDD | the power bit; 20 ms off and 20 ms on | yes | stored |
| SDEDM | state (bits 0 to 3), FIFO level (4 to 8) | yes | yes, fewer states |
| SDEDM | thresholds, FORCE_DATA_MODE, the waiting states | yes | no |
| SDHCFG | SLOW_CARD, bus width | yes | ignored |
| SDHCFG | the interrupt enables | yes | yes |
| SDHBCT, SDHBLC | block size; block count, 9 bits | yes | yes; the width is Linux's |
| SDDATA | a FIFO of 16 words | yes | yes; a word too many is dropped |

QEMU answers no read of SDARG, SDTOUT, SDCDIV and SDHCFG, so the driver keeps their values.

To verify on hardware:
- Whether the block stops the card's clock when its FIFO is full, or loses words. Neither
  source says; Linux works as if it stopped. The driver fails a request that lost words.
- Whether a reset frees a command that never ends, and whether FORCE_DATA_MODE ends a
  canceled transfer. If not, each request fails at `command_limit`.
- What a command and a read report with no card in the slot, with and without pull-ups.
- Whether BUSY_IRPT comes for a CMD12 after a write whose card is not busy any more. Linux
  relies on it. If not, such a stop fails at `wait_limit`. (For CMD7, and CMD12 after a
  read, the driver asks for no end of busy, as Linux does.)
- Whether SDVDD switches a card's supply on any board. The Pi's slot has its own.
- Whether REW_TIME_OUT and CRC16 raise an interrupt. If not, a loop that sleeps sees them
  at `sd::card`'s timer (1 s).
- The core clock's real behaviour under load, and the 25 MHz card clock.

## Not supported
- GPIO: a toggle (no register for it), per-pin drive, slew or hysteresis (per group:
  `pads<B>`), edges and a level wait on one pin at once (GPEDS has one bit for both),
  asynchronous edge detection (GPAREN, GPAFEN), the BCM2711's pull registers
  (GPIO_PUP_PDN_CNTRL).
- CPRMAN: programming the PLLs and their channels (the firmware owns them), the VPU,
  H264, ISP, V3D, DSI and HDMI generators.
- The raw OTP registers; the private-key rows.
- Sending on the mini UART by its interrupt: it is polled. `mini_uart_receiver` receives
  by its interrupt. The PL011 is in `hal/arm`.
- Firmware calls beside live work through the plain calls, which block the core ("Limits
  and frames"): `question` is for that.
- FIQ routing. (The BCM2836 mailboxes are supported: `local_intc::send`, `mailbox` and
  `clear`, the inter-core doorbell `platforms/aarch64-kernel` uses.)
- The BCM2711's RNG200 (a different block; QEMU does not model it) and its GIC-400 path
  for these peripherals (the GIC driver is `hal/arm`'s `gicv2.hpp`).
- The watchdog's countdown on QEMU (QEMU resets at once); it is checked against the model.
- BSC: 10-bit addresses, a read before another segment (as Linux), segments over 65535
  bytes, arbitration loss and bus recovery (the block has neither multi-master support
  nor SCL control), BSC slave (the SPI/BSC slave block).
- SPI0: words other than 8 bits, LSB first, half duplex, LoSSI, DMA mode, the 3-wire
  bidirectional mode, chip-select set-up or hold above half a clock.
- AUX SPI: LSB first, modes 1 and 3 (no CPHA), active-high chip selects, words over 24
  bits, chip-select set-up above a clock or hold above half of one.
- DMA: 2D mode, 128-bit widths, the DMA4 channels (BCM2711), the SPI, PCM and PWM drivers'
  DMA modes.
- PCM: DMA and interrupts, more than two channels, PDM, gray-code input. PWM: the FIFO,
  the serialiser and the spread-pulse mode.
- SDHOST: DMA (DREQ 13), blocks above 1024 bytes or 511 in a request, SDIO cards and their
  interrupt, card detect, the firmware's divisor.

## Verification
- Host tests against register models that check the device's rules, in virtual time where
  the driver waits, and with the shared contract suite of each concept: `bcm2835_test` and
  the others in `tests/README.md`; `bcm2835_gpio_asm_check` (the code a static pin
  compiles to).
- `bcm2835_sdhost_test`: `sd::card` and the block contract over SDHOST's model, each error
  and bound, late polls and lost words; booted as `rpi_3b_sdhost_qemu`.
- Booted on QEMU raspi3b (`platforms/aarch64-kernel`): `kernel_bus_raspi3b_qemu`,
  `kernel_bus_irq_raspi3b_qemu`, `kernel_soc_raspi3b_qemu`, `kernel_bcm_raspi3b_qemu` and
  the others in `tests/README.md`. QEMU ends every bus and DMA operation inside the access
  that starts it, so waiting for one by interrupt is shown on the models only.
- Per-test evidence, the survivors and two mutations without a spec are in
  `tests/README.md`; the mutation specs are in `tests/mutations.json`.

## Benchmarks
`benchmarks/bcm2835_bench.cpp` times the property parser and the drivers' register
sequences over the models. No host numbers are recorded yet; they go here from a quiet
run (`tools/bench/collect.py bcm2835_bench`). The guest-timed costs are in
`platforms/aarch64-kernel` (`kernel_runtime_bench_qemu`).
