# bcm2835

Status: experimental (0.1.0). Decisions 0025, 0050.

Drivers for the BCM2835-family peripherals the Raspberry Pi 3 (BCM2837) and, where the
block is unchanged, the Pi 4 (BCM2711) share. Header-only templates over a
`regs::block` bus: `regs::mmio_bus` on a board, `regs::sim_space` in the tests. Every
address, interrupt and clock comes from the device tree (the platform translates the
nodes' `reg` through the bus ranges); nothing here knows a board.

- `vtr/bcm2835/intc.hpp`: `armctrl<B>`, the BCM2835 interrupt controller (two GPU banks
  and the basic bank, 72 lines numbered `bank * 32 + irq` from the binding's
  `<bank irq>` cells in a space of 96, `armctrl_lines`, basic 8 to 31 unused), and
  `local_intc<B>`, the BCM2836 per-core controller (the generic-timer, mailbox and GPU
  routing). `armctrl::next_pending()` walks the basic bank, then the GPU interrupts
  basic_pending shows as shortcuts (bits 10 to 20: GPU 7, 9, 10, 18, 19, 53 to 57, 62),
  then the GPU banks through bits 8 and 9, as Linux's irq-bcm2835 does, so a shortcut
  interrupt is found whether or not the silicon also sets bit 8 or 9; a line is enabled
  and disabled one bit at a time (the registers are write-1-to-set and write-1-to-clear).
- `vtr/bcm2835/system_timer.hpp`: the 1 MHz free-running counter (`count()` reads the
  high word twice so a carry between the halves is never torn) and its four compare
  channels; channels 0 and 2 belong to the VideoCore and are refused. A channel matches
  on equality only, so `arm` reads the counter back after writing the compare and
  answers `compare::passed` when the time had already come (the caller fires by hand)
  instead of a match 71.6 minutes later. `system_clock<B>` is a `time::clock`.
- `vtr/bcm2835/aux_uart.hpp`: the mini UART (`aux_uart<Aux, Uart>`), 8N1 with the
  divisor computed from the core clock (`mini_uart_divisor`, refused when out of range),
  both FIFOs cleared at `init`.
- `vtr/bcm2835/mailbox.hpp`, `firmware.hpp`: the VideoCore mailbox (`mailbox<B>::call`;
  a call that ended without its answer leaves the buffer the VideoCore's, so the next
  call first waits for that answer, `reclaim`, and is refused with `abandoned` without
  touching the buffer until it comes),
  the property-channel buffer (`property_buffer`, bounds-checked tag parser) and
  `firmware<B, Memory>`, the property calls the platform makes (board and firmware
  revisions, ARM and VideoCore memory, MAC address, clock rates, power, temperature).
- `vtr/bcm2835/rng.hpp`: the hardware RNG (`rng<B>`) and `rng_hw<B>`, its adapter to
  `random::hardware_source` (the platform entropy source on the Pi 3, whose A53 has no
  FEAT_RNG).
- `vtr/bcm2835/pm.hpp`: the power-management block's watchdog, reset and power-off
  (`pm<B>`), every write carrying the PM password.

Phase 13f (decision 0092):

- `vtr/bcm2835/gpio.hpp`: `gpio_bank<B, Edges = false>`, the no-OS implementation of
  the portable GPIO concepts (`vtr::gpio`, decision 0088) over GPFSEL, GPSET, GPCLR,
  GPLEV, the event registers and GPPUD. `take_gpio<N>()` (claimed at compile time; a
  write is one store of a constant mask at a constant offset, `bcm2835_gpio_asm_check`)
  and `take_gpio(n)`; `take_output` writes the level before the function, so the line
  moves once; a pin given back is disarmed and an output becomes an input. Pin mux
  (`select`, `function`: GPFSEL read-modify-write) and the pull (`configure_pad`: GPPUD's
  set-up and hold of 150 cycles, timed by GPLEV reads). A pin is not a `toggle_output`
  (the block has no toggle register). With `Edges`, edge interrupts: `arm`,
  `wait_edge`, and `poll()` (the event source), which clears the status it reads,
  reports a pin armed for both edges as the edge its level shows, and counts status on
  pins nobody armed (`stray()`). `pads<B>`: drive strength, slew and hysteresis per
  group of pins (0 to 27, 28 to 45, 46 to 53), in the PM block with its password.
- `vtr/bcm2835/cprman.hpp`: `cprman<B>`, the clock manager. The PLLs (A, B, C, D, H) and
  their channels are read (rates from NDIV, FRAC, PDIV and the prescaler bit; a powered
  down or reset PLL is 0), never written. The ARM's generators (GP0 to GP2, PCM, PWM,
  UART, EMMC, TSENS, TIMER) are programmed by `set_rate`: stop, wait for BUSY to clear
  (bounded), DIV, then SRC and MASH, then ENAB in a write of its own, every write with
  the password; `divisor_for` rounds to the generator's fraction width and refuses
  divisors past DIVI or under MASH's minimum. The VPU's clock is the firmware's.
- `vtr/bcm2835/thermal.hpp`: `thermal<B>`, the temperature sensor (started from reset
  unless the firmware started it; a bounded wait for a valid conversion; the
  coefficients the tree's thermal zone gives, Linux's -538 and 407000 by default).
- `vtr/bcm2835/revision.hpp`: the board revision code decoded (`decode_revision`: new
  and old style; board type, SoC, memory, manufacturer, revision), the names and
  compatibles of each board and SoC, the SoC's core (MIDR part), and `check_board`, the
  running board against the one a composition was built for.
- `vtr/bcm2835/framebuffer.hpp`: the framebuffer through the property channel, allocated
  in one message (sizes, depth, pixel order, offset, allocate, pitch) and accepted only
  as asked: every tag answered, the sizes, depth and order as requested, the pitch and
  size holding the screen, the buffer inside the VideoCore's 1 GiB and outside the
  ARM's memory; otherwise it is given back. Blank, pan and palette; `fb_info::pixel`
  packs a colour for the depth and order.
- `firmware.hpp` gained the calls the phase needs: the board's serial and model, the
  customer OTP rows, the clocks the firmware owns (rate, range, measured rate, state,
  setting both), power domains (state, timing, `set_power_domain`), the temperature
  limit and the throttling state, each refused (`firmware_refusal`) when the answer
  names another id, the device does not exist or did not reach the state asked for.

Phase 13f, the buses and DMA (decision 0094, proposed). The bus drivers are polled
`io::event_source`s: `poll()` moves the one active transaction on and completes it,
`next_due()` says when to poll again, a queue of `Depth` op slots (`op_queue.hpp`, over
`io::op_table`) holds the rest, and the in-flight operation owns the lease.

- `vtr/bcm2835/bsc.hpp`: `bsc<B, Clock>`, a BSC I²C master (BSC0, BSC1; BSC2 is the
  HDMI's), the no-OS `i2c::controller`. CDIV is the smallest even divider at or below
  the device's rate, the delays a sixteenth and a quarter of it, CLKT the stretch bound
  in SCL clocks (saturated at 16 bits). Segments chain with repeated STARTs: the next
  segment's DLEN and ST are written once the current one's bytes have all left the FIFO
  (DLEN 0, TXE), before its last byte ends; a START queued too late is a STOP and a new
  START (`missed_restarts()`), and one the controller took after its STOP (DONE and TA)
  is not started twice. ERR with nothing moved is nack_address, a NACK in a segment
  that DLEN shows never began is the previous segment's last byte, otherwise nack_data
  at DLEN's byte; CLKT is clock_stretch_timeout; DONE before every byte moved is fault.
- `vtr/bcm2835/spi0.hpp`: `spi0<B, Clock>`, SPI0, an `spi::controller`: 8-bit words, MSB
  first, full duplex, modes 0 to 3, CE0 and CE1 of either polarity (CSPOLn written at
  attach), CDIV even (65536 written as 0), the FIFO filled while TXD (a full receive FIFO
  stops the clock), each chip select's idle time kept between transactions.
- `vtr/bcm2835/aux_spi.hpp`: `aux_spi<Aux, B, Clock>`, SPI1 or SPI2: variable-width
  entries of 1 to 24 bits, every word but the last through TXHOLD (the chip select stays
  asserted), the last through IO; modes 0 and 2, CE0 to CE2 active low, SPEED from the
  core clock; AUX_ENABLES set read-modify-write (the mini UART shares it).
- `vtr/bcm2835/pins.hpp`: the bus blocks' pin groups (`pin_groups::bsc0`, `bsc1`, `spi0`,
  `spi1`, `spi2`, `pwm_*`, `pcm`, `gpclk0` to `gpclk2`) and `route(bank, group)`.
- `vtr/bcm2835/dma.hpp`: `dma_channel<B, Domain, Clock>`, one legacy DMA channel (0 to
  14), refused unless the tree's `brcm,dma-channel-mask` gives it to the ARM. `copy`,
  `to_peripheral` and `from_peripheral` (DREQ-paced, the peripheral's FIFO address
  fixed), whole words, chained control blocks past a block's limit (65532 bytes on a
  lite channel, or `max_block_bytes`). Through a `machine::dma_domain`: the control
  blocks (the caller's 32-byte-aligned span, mapped once at `init`) are mapped
  `to_device` per transfer after they are written, the source `to_device` and the
  destination `from_device` for the transfer's life.

Example: `examples/firmware_example.cpp` (the property calls over the mailbox model).

Untrusted input: the firmware's property-channel answers (`property_buffer::find_in`), fuzzed by `bcm2835_property_fuzz`; the board revision code, the throttling word and the framebuffer's answer (`decode_revision`, `throttle_state`, `parse_framebuffer`), fuzzed by `bcm2835_firmware_fuzz`
Footprint gate: `bcm2835_footprint`, `kernel_footprint`

## Files

Every header is in `include/vtr/bcm2835/`; each driver is over a `regs` bus.

- `bcm2835.hpp`: the umbrella header.
- `aux_uart.hpp`: the auxiliary mini UART, the Pi 3's and Zero 2 W's console when
  Bluetooth holds the PL011.
- `aux_spi.hpp`: the auxiliary SPI masters SPI1 and SPI2 (decision 0088's SPI controller).
- `spi0.hpp`: the SPI0 block (decision 0088's SPI controller).
- `bsc.hpp`: the BSC I2C masters BSC0 to BSC2 (decision 0088's I2C controller).
- `gpio.hpp`: the GPIO block's 54 pins (decision 0088's GPIO concepts).
- `pins.hpp`: the pins each bus block reaches and their alternative functions.
- `op_queue.hpp`: the submission queue the bus drivers (BSC, SPI0, the AUX SPIs, DMA)
  share.
- `dma.hpp`: the DMA engine's legacy channels 0 to 14.
- `intc.hpp`: the BCM2835 interrupt controller and the BCM2836 per-core local one.
- `system_timer.hpp`: the 1 MHz system timer and its four compare channels.
- `cprman.hpp`: the clock manager: the PLLs read, the per-peripheral clocks set.
- `pm.hpp`: the power-management block's watchdog, reset and power-off.
- `rng.hpp`: the hardware random-number generator, an entropy source.
- `thermal.hpp`: the on-chip temperature sensor.
- `mailbox.hpp`: the VideoCore mailbox and the firmware's property channel on it.
- `firmware.hpp`: the property channel as calls, over a request buffer the caller owns.
- `framebuffer.hpp`: a framebuffer through the property channel's framebuffer tags.
- `revision.hpp`: board and SoC detection from the board revision code.

## Ownership and lifetime
The drivers own no memory. `firmware` borrows the caller's 16-byte-aligned word buffer
for the property message and owns it for the duration of one call: it cleans the buffer
to memory before the doorbell and invalidates it after the answer, through the
`Memory` policy (`phys_of`, `clean`, `invalidate`), so a non-coherent board sees what the
VideoCore wrote. The bus address it hands the VideoCore is the physical address plus the
offset from the tree's `dma-ranges` (`0xc0000000` on the Pi 3, uncached alias).

The bus drivers and the DMA channel hold a transfer's lease (or, for a DMA copy, both)
in its op slot from submit to completion; an abandoned transfer keeps running until it
ends or its bound passes, and its leases are given back then (a DMA copy's destination at
completion, the source with the slot). `dma_channel::copy` keeps the destination in the
awaiter until the slot takes it, so a refused or canceled copy returns both. The DMA
channel borrows its control blocks from the caller for its life (unmapped in the
destructor). A domain map failure, or an address past 32 bits, is `unaddressable`.

## Bounded waits
Every wait on a register has a bound and a counter: CPRMAN's BUSY
(`cprman_max_polls`, `clock_error::busy`, `timeouts()`), the thermal sensor's VALID
(`thermal_max_polls`), GPPUD's set-up and hold (150 reads each), the mailbox's full and empty flags
(`mailbox_max_polls`, `mailbox_error::busy` or `no_answer`), the mini UART's transmit
FIFO (`aux_uart_max_polls`, a dropped byte is counted), the RNG's FIFO
(`rng_max_polls`, `timeouts()`). An answer on another channel is counted (`foreign()`)
and skipped, at most `mailbox_max_polls` times; `reclaim`'s wait for a late answer is
bounded the same way.

The bus drivers never spin: each transaction has a deadline (twice its time on the bus,
plus the BSC's stretch bound, plus a slack), checked at every `poll()`, and a transaction
past it is `timeout` with the block stopped and the bytes known to have moved
(`timeouts()`). A DMA transfer's bound is its length at `min_bytes_per_second` plus a
slack; at the bound or a cancel the channel is paused, the writes in flight waited out
(`dma_max_polls`, counted in `stuck_writes()`) and the channel reset.

## Known hazards
- QEMU's GPIO has no pulls, pads, edge detection or GPIO interrupts (GPLEV mirrors
  GPSET and GPCLR), and moving pins 48 to 53 reparents its SD card: edges, pulls and
  pads are checked against the register model only (`gpio_model.hpp`), the silicon in
  phase 15.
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
  1; the SPI chip selects' half-clock lead and lag; the DMA engine's DEBUG.LITE on
  channels 7 to 14 and WAITING_FOR_OUTSTANDING_WRITES on a pause.
- The BSC's repeated START is queued in the last byte's time on the wire. A poll that
  comes later gives STOP and START (the transaction still completes; `missed_restarts()`
  counts it): a device that loses its register pointer at a STOP needs `poll()` called
  within a byte time (90 µs at 100 kHz) while a write-then-read runs.
- QEMU 11's BSC ends a transfer the moment DLEN reaches 0, so every repeated START is
  STOP and START there; it keeps TA after a NACK and does not count the NACKed byte, so a
  data NACK reads as the byte before it (at the first data byte, as nack_address).
  QEMU's DMA runs a whole chain at the CS write and has no DREQ pacing, no lite channels
  (DEBUG reads 0) and no pause.
- Polled only: the BSC, SPI and DMA interrupt lines are not used yet.

## Allocation
None. Each driver is the size of its bus (one pointer) plus its counters. A `gpio_bank`
without edges is its bus and 8 bytes of claims; with them it adds 54 latches and the
enable copies. A static pin is two pointers, a run-time pin three.

## Not supported
- GPIO: a toggle (no register for it), per-pin drive, slew or hysteresis (per group:
  `pads<B>`), level-triggered and asynchronous edge detection (GPHEN, GPLEN, GPAREN,
  GPAFEN), the BCM2711's pull registers (GPIO_PUP_PDN_CNTRL).
- CPRMAN: programming the PLLs and their channels (the firmware owns them), the VPU,
  H264, ISP, V3D, DSI and HDMI generators.
- The raw OTP registers; the private-key rows.
- Interrupt-driven mini UART and VideoCore mailbox (both polled); the PL011 is in
  `hal/arm`.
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
  bits.
- DMA: 2D mode, 128-bit widths, the DMA4 channels (BCM2711), interrupt completion, the
  SPI, PCM and PWM drivers' DMA modes.
- PCM/I²S, PWM and GPCLK as `i2s`, `pwm` concepts: not yet (the phase file says what is
  left).

## Verification
`tests/bcm2835_test.cpp` against register models (`tests/models.hpp`): every driver's
register sequence and its refusals (lines past the banks, channels 0 and 2, divisors out
of range, misaligned buffers, a firmware that never answers or answers on another
channel, tags past the buffer, an RNG that never fills, writes without the password),
with the model's `faults()` at zero; a shortcut-only GPU interrupt found; a compare the
counter already passed reported; the buffer of a call that timed out left untouched
until its late answer is taken; the mini UART's FIFOs cleared by `init`. The models check the device's rules (the PM
password, write-1-to-clear, the mailbox's FIFO flags). On QEMU raspi3b
(`platforms/aarch64-kernel`): `kernel_bcm_raspi3b_qemu` (the system timer's match by
interrupt through both controllers, the generic timer through the local controller, the
RNG as the entropy source), `kernel_mini_uart_raspi3b_qemu`, `kernel_reset_raspi3b_qemu`,
`kernel_poweroff_raspi3b_qemu`, and `kernel_validate_raspi3b_qemu` (the firmware calls).

Phase 13f:
- `bcm2835_gpio_test` against `tests/gpio_model.hpp` (a GPIO block with per-pin wire,
  driver and pull state, write-1-to-clear event status, GPPUD's timing checked; the pads
  with their password): the GPIO contract suite with static and run-time pins, the level
  before the function, claims and give-back, the GPFSEL field, the pull's sequence and
  the refused pad options, the pad groups, edge kinds, stray status, give-back disarms.
  `bcm2835_gpio_asm_check`: AArch64 code (clang-20, -O2) for `take_gpio<17>()`'s write
  over the run-time base (`ldr` of the base, `mov #0x20000`, `str [x, #28]`), with a
  fixed base, a read, and a run-time pin.
- `bcm2835_soc_test` against `tests/clock_models.hpp` (CPRMAN at QEMU raspi3b's reset
  values, BUSY, the password and the reshaping rules checked; the thermal sensor): PLL,
  channel and generator rates, MASH and fractions, set_rate's sequence, a generator that
  never stops, every refusal, divisor rounding; the sensor's start, a firmware-started
  sensor, no valid conversion, the conversion; the revision codes and board checks.
- `bcm2835_firmware_test` against `tests/firmware_model.hpp` (written from the
  firmware's property interface: every tag the drivers send, with faults for unknown
  tags, wrong ids, a stuck power domain, short answers and each framebuffer refusal):
  serial, model, OTP, clocks, power domains, temperature, throttling and its sticky bits,
  the framebuffer (allocated, each fault refused and given back, requests refused before
  sending, blank, pan, palette, the answer's checks on words written by hand).
- On QEMU raspi3b, `kernel_soc_raspi3b_qemu` (`platforms/aarch64-kernel/demo/soc_demo.cpp`):
  the board and SoC from the revision code against the tree and MIDR, the OTP rows,
  `take_gpio<17>()` and `take_gpio(27)` driven and read back, ALT0, a pull; CPRMAN's
  PLLD and UART rates against the tree's UART clock, GP0 programmed, reprogrammed and
  stopped; the sensor (20.178 °C: QEMU's 25 °C through its offset, under Linux's
  coefficients) beside the firmware's 25 °C, limit and throttling; the firmware's
  clocks and the USB domain; a 640x480 framebuffer drawn in four colours, which the
  harness checks in a screendump (`qemu_run.py --screendump-after`, `--pixel`).
  `rpi_3b_no_function_qemu` and `rpi_zero_2w_no_function_qemu` check the board against
  the composition (the Zero 2 W image on raspi3b: another board with its SoC).
- Mutations (`tools/mutate.py`, 2026-12-13): 30 of 30 killed. Each removes a behaviour:
  GPPUD's wait, level before function, stray counting, the event clear, the
  both-edge kind, give-back disarm and output-to-input, the per-pin pad refusal, the
  GPFSEL field, the pads and CPRMAN passwords, the BUSY wait, ENAB alone, the PLL
  prescaler, MASH minimums and integer rounding, thermal VALID and the firmware-started
  sensor, the bus alias, ARM overlap, offset and pitch checks, id echoes, not_changed,
  no_device, a rate of 0, the OTP range and echo, the board check, old-style codes.
  The three tests build with `_GLIBCXX_ASSERTIONS`, so an `error()` read on a value
  aborts. Without it, one mutant survived by reading the value's bytes as an error.
- `bcm2835_firmware_fuzz`: 14.3 million runs in 60 s from the seed corpus, no finding.

Phase 13f, the buses and DMA (decision 0094). Each test drives its driver and model in
virtual time (`tests/bus_drive.hpp`: poll until no progress, then move the model's clock
to the next bus event or the driver's bound), and checks the model's `violations` and
`faults()` at zero.
- `bcm2835_bsc_test` against `tests/bsc_model.hpp` (a BSC with an event-driven bus:
  START, address, bytes, STOP in SCL periods, clock stretching against CLKT, DLEN's
  counter apart from its register, a START queued while active taken as a repeated
  START, a NACK dropping it; faults: stall, early DONE, a stretch past the bound): the
  I²C contract suite; CDIV, DEL and CLKT for 100 and 400 kHz, CLKT saturated; one
  transfer with a repeated START; a START queued too late (STOP and START, counted) and
  one queued while the STOP goes out (taken once); segments of one byte chained one
  START at a time; 40- and 45-byte transfers through the 16-byte FIFO; a refused
  repeated START (nack_address after the bytes before it); NACKs at the last byte
  before a restart and mid-segment; unsupported shapes; stretching inside the bound; a
  stall (timeout at 2 × 29 clocks + 27 ms, the controller stopped, the bus usable); early
  DONE (fault); a full queue and an abandoned transfer.
- `bcm2835_spi_test` against `tests/spi0_model.hpp` (SPI0 with its FIFOs, CS lines of
  either polarity, a byte every 8 SCL periods, RXF stopping the clock; faults: stall,
  a stray byte): the SPI contract suite; the divider (65536 written as 0); refusals; an
  active-high chip select idling low; 200 bytes through the FIFO; the idle time; a stall
  (timeout, the chip select released); a stray byte (fault); the queue and abandon.
- `bcm2835_aux_spi_test` against `tests/aux_spi_model.hpp` (SPI1 or SPI2 and
  AUX_ENABLES; variable-width entries, TXHOLD and IO, a word received into a full FIFO
  lost): the SPI contract suite on SPI1 and SPI2; SPEED and AUX_ENABLES (the mini UART
  kept); one chip-select assertion for ten entries; 12- and 24-bit words; the modes; the
  idle time; a stall and a stray word.
- `bcm2835_dma_test` against `tests/dma_model.hpp` (15 channels, lite on 7 to 14, a word
  every 10 ns or every 1 µs when DREQ paces it, the control block read from memory, the
  pause and the outstanding writes; a cache model of a non-coherent SoC, the CPU's
  64-byte lines apart from memory, `clean` writing dirty lines back and `invalidate`
  cleaning and dropping them as DC CIVAC does) through `machine::linear_dma_domain` over
  the Pi 3's window (bus 0xc0000000): a copy whose source and destination are dirty in
  the cache arrives and reads back; a domain that maintains nothing is caught (the
  engine reads a stale control block); a coherent domain does no maintenance; init's
  refusals (the firmware's channel, channel 15, unaddressable blocks); chains on a lite
  channel and with `max_block_bytes`; a cancel in the second block (bytes moved across
  blocks); malformed and unreachable requests (both leases back); DREQ-paced transfers
  to and from a FIFO address; an engine error (fault, reset, usable after); the bound
  (timeout, stuck writes counted); a cancel in flight; a queued cancel and an abandoned
  copy whose leases come back when it ends.
- On QEMU 11.1.4 raspi3b, `kernel_bus_raspi3b_qemu` (`demo/bus_demo.cpp`, 0.5 s): BSC1
  routed to GPIO 2 and 3 (ALT0 read back), `at24c-eeprom` on `i2c-bus.1`: 0x60 absent is
  nack_address, the EEPROM answers a probe, takes 8 bytes at 0x10 and returns them
  through write_read (QEMU's one missed restart counted); DMA channel 4 of the tree's
  mask 0x7f35 copies 256 bytes, then 3072 bytes in a chain of three 1 KiB blocks, through
  the non-coherent domain of dma-ranges (bus 0xc0000000).
- Mutations (`tools/mutate.py`, 2026-12-13): 24 killed. BSC: chaining only once the FIFO
  is empty, a START taken after STOP not restarted, missed restarts counted, CLKT
  saturated, NACK placed in the segment before, the bound, DONE with a byte left in the
  FIFO, DEL. SPI0: the idle time, CSPOLn, a stray byte. AUX SPI: TXHOLD, AUX_ENABLES
  read-modify-write, a stray word, the idle time, MSB alignment. DMA: the control blocks
  and the source cleaned, the destination invalidated after, bytes moved across blocks,
  stuck writes counted, the lite block limit, the peripheral address fixed, the
  firmware's channels refused. Four survivors were redundant code, removed: a DLEN check
  beside the FIFO checks at DONE, a recursive step (poll steps again), SPI0's cap on
  bytes in flight (RXF stops the clock), the DMA's own release of an abandoned copy's
  destination (the op table releases the payload). One survives as a defensive line:
  AUX SPI's four entries in flight, which in the model (register accesses take no
  virtual time) the transmit FIFO's depth already bounds. Two first mutants (the control
  blocks and source mapped from_device) were equivalent, since invalidation is DC CIVAC
  and cleans too; they were replaced by mapping without maintenance.
- No fuzz target: the bus and DMA drivers parse no input (status bits and counters,
  each bounded where it indexes: `moved()` checks CONBLK_AD against the chain).

## Benchmarks
`benchmarks/bcm2835_bench.cpp` times the property parser and the drivers' register
sequences over the models. Not yet measured: the machine was shared (load average 60 to
87) while this landed; numbers go here at the first quiet run
(`tools/bench/collect.py bcm2835_bench`). The guest-timed costs are in
`platforms/aarch64-kernel` (`kernel_runtime_bench_qemu`).
