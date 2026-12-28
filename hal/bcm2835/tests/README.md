# bcm2835 tests

The evidence behind the Verification summary in `../README.md`. The register models are in
`hal/bcm2835/include/vtr/bcm2835/testing/`, called `testing/` here. The mutations are in
`mutations.json` (`tools/mutate.py --spec hal/bcm2835/tests/mutations.json`).

## bcm2835_test

`tests/bcm2835_test.cpp` against register models (`testing/models.hpp`): every driver's
register sequence and its refusals (lines past the banks, channels 0 and 2, divisors out
of range, misaligned buffers, a firmware that never answers or answers on another channel,
tags past the buffer, an RNG that never fills, writes without the password), with the
model's `faults()` at zero; a shortcut-only GPU interrupt found; a compare the counter
already passed reported; the buffer of a call that timed out left untouched until its late
answer is taken; a request's 1 s on a clock the test moves, with no answer, a late one
that uses part or all of it, a mailbox that stays full, and an answer that came while an
interrupt handler ran; a lost answer waited for once, then only looked for, behind other
messages too, while a second object asks from its own buffer; a watchdog time past the
count refused, the running one left alone; the mini UART's FIFOs cleared by `init`. The
models check the device's rules (the PM password, write-1-to-clear, the mailbox's FIFO
flags).

## bcm2835_question_test

A question that is asked again and again (`question.hpp`), against the mailbox's model,
which holds eight messages, may stop, answer late, refuse, or lose a message.

- It ends after a second without an answer, and works again when the firmware does. A
  request that may still be answered is not written again, and an answer to an old copy is
  not taken for a new one.
- A firmware that stopped fills the mailbox, and `why()` is then `busy`. Each error code
  of the firmware ends the question at once with its reason, and the next one is new.
- An answer whose message was lost, or which a blocking call dropped, is found in the
  buffer.

## bcm2835_gpio_test and bcm2835_gpio_asm_check

`bcm2835_gpio_test` against `testing/gpio_model.hpp` (a GPIO block with per-pin wire,
driver and pull state, write-1-to-clear event status, GPPUD's timing checked; the pads
with their password): the GPIO contract suite with static and run-time pins, the level
before the function, claims and give-back, the GPFSEL field, the pull's sequence and the
refused pad options, the pad groups, edge kinds, stray status, give-back disarms; an edge
at each step of a poll reported once (the model moves a pin right after a chosen register
access); level waits: the detector off before the status is cleared, a pulse, edges
refused beside one, a pin given back (its next owner may wait at once) and a task destroyed;
each of the six detectors left on by firmware, turned off on a stray status and by `arm`.

`bcm2835_gpio_asm_check`: AArch64 code (clang-20, -O2) for `take_gpio<17>()`'s write
over the run-time base (`ldr` of the base, `mov #0x20000`, `str [x, #28]`), with a fixed
base, a read, and a run-time pin.

## bcm2835_soc_test

Against `testing/clock_models.hpp` (CPRMAN at QEMU raspi3b's reset values, BUSY, the
password and the reshaping rules checked; the thermal sensor): PLL, channel and generator
rates, MASH and fractions, set_rate's sequence, a generator that never stops, every
refusal, divisor rounding; the sensor's start, a firmware-started sensor, no valid
conversion, the conversion; the revision codes and board checks.

## bcm2835_firmware_test and the fuzz targets

`bcm2835_firmware_test` against `testing/firmware_model.hpp` (written from the firmware's
property interface: every tag the drivers send, with faults for unknown tags, wrong ids,
a stuck power domain, short answers and each framebuffer refusal): serial, model, OTP,
clocks, power domains, temperature, throttling and its sticky bits, the framebuffer
(allocated, each fault refused and given back, requests refused before sending, blank,
pan, palette, the answer's checks on words written by hand).

`bcm2835_gpio_test`, `bcm2835_soc_test` and `bcm2835_firmware_test` build with
`_GLIBCXX_ASSERTIONS`, so an `error()` read on a value aborts. Without it, one mutant
survived by reading the value's bytes as an error.

`bcm2835_firmware_fuzz`: 14.3 million runs in 60 s from the seed corpus, no finding.

## The buses and DMA (decision 0094)

Each test drives its driver and model in virtual time (`testing/bus_drive.hpp`: poll until
no progress, then move the model's clock to the next bus event or the driver's bound),
and checks the model's `violations` and `faults()` at zero.

- `bcm2835_bsc_test` against `testing/bsc_model.hpp` (a BSC with an event-driven bus:
  START, address, bytes, STOP in SCL periods, clock stretching against CLKT, DLEN's
  counter apart from its register, a START queued while active taken as a repeated
  START, a NACK dropping it; faults: stall, early DONE, a stretch past the bound): the
  I²C contract suite; CDIV, DEL and CLKT for 100 and 400 kHz, CLKT saturated; one
  transfer with a repeated START; a START that comes too late, one queued while the STOP
  goes out and one whose segment ended unseen (each `late` and counted, or taken once and
  a success where the board allows STOP and START); segments of one byte chained one
  START at a time; 40- and 45-byte transfers through the 16-byte FIFO; a refused
  repeated START (nack_address after the bytes before it); NACKs at the last byte before
  a restart and mid-segment; unsupported shapes; stretching inside the bound; a stall
  (timeout at 2 × 29 clocks + 27 ms, the controller stopped, the bus usable); early DONE
  (fault); a full queue and an abandoned transfer.
- `bcm2835_bsc_lines_test`, the same model beside `testing/gpio_model.hpp`, whose wires the
  test holds: the contract suite with a controller that looks at its lines, polled and by
  interrupt; SDA or SCL low before a START (`bus_stuck` after one clock, nothing sent, and
  the next transaction made once the wire is free); a target that lets SDA go low while it
  sends (`bus_stuck`, not zeros); a wire that rises slowly, and a poll that comes late; two
  register reads for a transaction; a refused address keeps its own error; pins 44 and 45.
- `bcm2835_spi_test` against `testing/spi0_model.hpp` (SPI0 with its FIFOs, CS lines of
  either polarity, a byte every 8 SCL periods, RXF stopping the clock; faults: stall, a
  stray byte): the SPI contract suite; the divider (65536 written as 0); refusals; an
  active-high chip select idling low; 200 bytes through the FIFO; the idle time; a stall
  (timeout, the chip select released); a stray byte (fault); the queue and abandon.
- `bcm2835_aux_spi_test` against `testing/aux_spi_model.hpp` (SPI1 or SPI2 and
  AUX_ENABLES; variable-width entries, TXHOLD and IO, a word received into a full FIFO
  lost): the SPI contract suite on SPI1 and SPI2; SPEED and AUX_ENABLES (the mini UART
  kept); one chip-select assertion for ten entries; 12- and 24-bit words; the modes; the
  idle time; a stall and a stray word.
- `bcm2835_dma_test` against `testing/dma_model.hpp` (15 channels, lite on 7 to 14, a word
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
  (timeout, stuck writes counted); a cancel in flight; a queued cancel, and an abandoned
  copy, which the next `poll()` stops and whose leases then come back; a chain whose last
  write is still out with ACTIVE clear (the manual's CS bit 28), not done until it lands; a
  destination that shares a cache line, refused; both priorities; an address past 32 bits;
  errors an earlier owner left in DEBUG (the model's reset does not clear them); a second
  init, which maps the control blocks once, a refused one, which leaves none mapped, and
  one during a transfer, refused.
- `poll()` is due after the cancel of a queued transfer, on each bus and the DMA channel,
  and a canceled wait for a chip select's idle time does not hold up another device.
- By interrupt (decision 0215): the bus tests run their contract suite again with the
  driver polled only when the model's line is high or at `next_due()`, and check that the
  line ends low; with the interrupts lost, a transfer the FIFO holds completes at the
  bound and a longer one is timeout; the BSC queues every repeated START in time.
  `bcm2835_dma_test`: one line rise per chain, the line shared by channels 11 to 14, a
  lost interrupt (the bound finds the end), and writes that do not land: the leases kept,
  given back when they land, leaked when the driver is destroyed first, a new driver
  refused until then, the control blocks overwritten and never read again, and a
  `paged_buffer_pool` that never lends a leaked buffer.
- `bcm2835_pl011_dma_test`: two `arm::pl011::port`s over two PL011 models
  (`vtr/arm/testing/pl011_model.hpp`) and one engine model with the non-coherent memory.
  The byte stream contract by interrupt, with the engine's interrupts lost, and without
  them; a quiet line polled no times in 1000 characters' time; errors and a BREAK in
  place; `poll()` late by `service_slack()`; rings of 256, 300 and 700 characters behind;
  flow control; an engine error each way; `stop()` in mid stream; writes that do not land
  each way; the constructor's refusals.

## The clock outputs, PWM and PCM (decision 0216)

- `bcm2835_gpclk_test` against `testing/clock_models.hpp` and `testing/gpio_model.hpp`.
- `bcm2835_pwm_test` against `testing/pwm_model.hpp` (RNG and DAT in effect at the period's
  end or at once, the synchroniser's BERR): the PWM contract suite under both readings;
  a canceled apply behind another due at once; a cancel at each step of an apply; the
  channels taking turns.
- `bcm2835_pcm_test` against `testing/pcm_model.hpp` (a bit clock at a time: the wire
  decoded by the frame's rules, FIFOs of 63 and 64 words, SYNC, TXSYNC and RXSYNC): the
  I²S contract suite; every format's wire; gaps at every phase of a frame in both
  directions; a read ended by closing its port, then another format opened.

## SDHOST (decision 0080)

- `bcm2835_sdhost_test` (39 cases) against `vtr/bcm2835/testing/sdhost_model.hpp`, with
  `sd::testing::sim_card` in the slot:
  - bring-up: the divisor, the refused core clock, the power bit's two pauses, an SDHC card
    at 4 bits and 25 MHz with its registers whole, R3's missing CRC; the block contract for
    SDHC and SDSC; a loop that sleeps whenever `poll()` allows it; a block below the FIFO's
    interrupt threshold;
  - each error: no answer, a bad CRC on a response or on any block either way, FAIL alone,
    no data, a card taken out, also from a block that reports no error for an empty slot;
    no block count left behind;
  - a late `poll()` in the three readings of a full FIFO (the block waits, loses words and
    says so, loses them silently), words left from an earlier transfer, words too many;
  - each bound, and the block after it: NEW that stays, also through a reset, a state
    machine that stays busy, a transfer or its last block that stops, busy without an end;
    no end of busy waited for after CMD7 and after a read's CMD12;
  - a cancel in every phase, refused requests, shutdown, also with a program that starts
    the host again when it is told, a stray interrupt, a data flag that stands in an idle
    block, a stale status; the card's pins on one controller only.
- `sdhost_status_fuzz`: SDHSTS, SDEDM and the FIFO from the input while requests run; every
  request ends within its bounds, and none writes past its lease. Whether the data is right
  is not looked at: a block that lies about its FIFO cannot be read rightly.
- Not tested, for want of a source: what a board adds (`../README.md`, "To verify on
  hardware").

No fuzz target for the buses, DMA, PWM and PCM: the drivers parse no input (status bits
  and counters, each bounded where it indexes: `moved()` checks CONBLK_AD against the
  chain).

## Boots on QEMU raspi3b (platforms/aarch64-kernel)

- `kernel_bcm_raspi3b_qemu` (the system timer's match by interrupt through both
  controllers, the generic timer through the local controller, the RNG as the entropy
  source), `kernel_mini_uart_raspi3b_qemu`, `kernel_reset_raspi3b_qemu`,
  `kernel_poweroff_raspi3b_qemu`, and `kernel_validate_raspi3b_qemu` (the firmware calls).
- `kernel_soc_raspi3b_qemu` (`platforms/aarch64-kernel/demo/soc_demo.cpp`): the board and
  SoC from the revision code against the tree and MIDR, the OTP rows, `take_gpio<17>()`
  and `take_gpio(27)` driven and read back, ALT0, a pull; CPRMAN's PLLD and UART rates
  against the tree's UART clock, GP0 programmed, reprogrammed and stopped; the sensor
  (25.178 °C: QEMU's 25 °C as the nearest count, under Linux's coefficients for the
  BCM2837) beside the firmware's 25 °C, limit and throttling; the firmware's clocks and
  the USB domain; a 640x480 framebuffer drawn in four colours, which the harness checks in
  a screendump (`qemu_run.py --screendump-after`, `--pixel`). `rpi_3b_no_function_qemu`
  and `rpi_zero_2w_no_function_qemu` check the board against the composition (the Zero 2 W
  image on raspi3b: another board with its SoC).
- `kernel_bus_raspi3b_qemu` (QEMU 11.1.4, `demo/bus_demo.cpp`, 0.5 s): BSC1 routed to
  GPIO 2 and 3 (ALT0 read back), `at24c-eeprom` on `i2c-bus.1`: 0x60 absent is
  nack_address, the EEPROM answers a probe, takes 8 bytes at 0x10 and returns them
  through write_read (QEMU's one missed restart counted); DMA channel 4 of the tree's
  mask 0x7f35 copies 256 bytes, then 3072 bytes in a chain of three 1 KiB blocks,
  through the non-coherent domain of dma-ranges (bus 0xc0000000).
- `kernel_bus_irq_raspi3b_qemu` (`demo/bus_irq_demo.cpp`), with the drivers' interrupts
  on: an EEPROM page through BSC1 and a chain of three blocks through DMA channel 4, whose
  lines each reach the driver through the BCM2835 controller and are low once it was
  polled (re-armed, neither fires again in 2 ms); the identity of a `w25q80` and 147 bytes
  more through SPI0. QEMU ends each operation inside the register access that starts it,
  so the first `poll()` finds it done, and SPI0's driver, which turns its interrupts on
  when it first has to wait, never does. Nor does QEMU's SPI0 drive a chip select: the
  flash answers one command a boot, and the select is checked on the model only.

## Mutations not in mutations.json

The DMA's "control blocks cleaned" and "source cleaned": the first mutants (mapping them
`from_device`) were equivalent, since invalidation is DC CIVAC and cleans too, and were
replaced by "mapping without maintenance". The domain has no mapping call that skips
maintenance (`machine::dma_direction` is `to_device`, `from_device` or `both`), so the
replacement is not reconstructed here.

## Survivors

- Four survivors were redundant code, since removed: a DLEN check beside the FIFO checks
  at DONE, a recursive step (poll steps again), SPI0's cap on bytes in flight (RXF stops
  the clock), the DMA's own release of an abandoned copy's destination (the op table
  releases the payload).
- One survives as a defensive line: AUX SPI's four entries in flight, which in the model
  (register accesses take no virtual time) the transmit FIFO's depth already bounds.
