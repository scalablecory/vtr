# 0088: Portable peripheral concepts: GPIO, SPI, I²C, I²S and PWM

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-13
- Phase: 13f
- Governs: `hal/bcm2835/`, `hal/designware/`, `hal/rp1/`, `hal/rp2350/`, `hal/sifive/`,
  `libraries/platform/adc/`, `libraries/platform/gpio/`, `libraries/platform/i2c/`,
  `libraries/platform/i2s/`, `libraries/platform/pwm/`, `libraries/platform/spi/`,
  `tests/freestanding/link_probe.cpp`

## Context
Phase 13f's bus drivers (BCM2835 GPIO, SPI, AUX SPI, BSC I²C, PCM/I²S, PWM and GPCLK;
RP1 GPIO, DesignWare SSI and I²C, PWM and I²S; SPI NOR) and phase 13c's LoRa radios are
written against portable concepts that do not exist yet. Decision 0036 gave buses their
shape (a controller serializes devices; a device binding owns its chip select or address
and its configuration; resources are move-only values, a static one a type) and left the
concepts to "land with their first driver". Decision 0039 gave drivers typed registers
over a `regs` bus and DMA domains.

One bus library exists: `serial-bus` (GPSDO HAT, 13e). Its transfers are synchronous and
complete before they return, which is right for the RP2350's short register exchanges
but blocks a cooperative core for the length of the transfer. A transfer on a 13f bus
can last milliseconds (a 4 KiB SPI NOR page at 10 MHz, an I²C EEPROM page at 100 kHz,
an audio buffer for its whole duration) and is completed by an interrupt or DMA. The
rules of the async I/O abstractions (decision 0011) apply: the in-flight operation owns
its buffers, cancellation is not reclamation, completions come from `poll()`, failures
suspend and device waits are bounded.

The requirements the plan and the architectural rules put on the concepts:
- GPIO: digital input, output and toggle as separate concepts; a compile-time pin folds
  to constant-offset MMIO, a run-time index pays for its index; edge interrupts as an
  awaitable that holds nothing the rules forbid across `co_await`; pin mux and pads a
  concept of their own.
- SPI: mode (CPOL, CPHA), bit order, word size, chip-select hold, full and half duplex.
- I²C: NACK, arbitration loss, clock-stretching timeout, repeated START.
- Each: a shared contract suite and a simulated implementation with fault injection;
  freestanding; a build not using a concept carries none of it.

## Alternatives
1. **Extend `serial-bus`** with asynchronous operations beside the synchronous ones. One
   library for SPI and I²C, but a GPSDO driver would carry the async machinery it does
   not use, the error vocabulary would be shared between a blocking and an async world
   whose failure modes differ (a canceled transfer has no synchronous meaning), and I²S,
   PWM and GPIO would still need homes.
2. **One `peripheral` library** with five headers. Header-only, so an unused header costs
   nothing in an image; but the footprint gate tracks components by namespace, a GPIO
   driver would depend (in CMake and in check-deps) on the SPI and I²S concepts, and the
   five would version together although their drivers land at different times.
3. **Five libraries** (`gpio`, `spi`, `i2c`, `i2s`, `pwm`) under `libraries/platform/`,
   each a header-only target with its own namespace, contract suite, simulated
   implementation and footprint gate (chosen).

For the operation shape of the four buses:
- **Callbacks** (as `usb`'s transfers): no coroutine frame, but the ownership and
  cancellation rules would be re-implemented per bus.
- **Awaiters over `io::op_table` and `io::slot_awaiter`** (chosen): the machinery
  virtio, uring and the block simulator already use, which keeps the buffer in a backend
  slot until terminal completion, matches completions by generation and handles abandoned
  awaiters. A bus driver's interrupt handler completes slots from `poll()`.

For a transaction's data:
- **Separate write and read buffers** (Linux's `spi_transfer` tx and rx pointers): two
  leases per operation, which an `op_slot` cannot hold.
- **One lease, segments over it** (chosen): a message is up to four segments covering the
  lease's active region in order; a write segment's bytes go out, a read segment's bytes
  are overwritten with what came in, an exchange segment does both (full duplex). The
  caller lays out `[command][space for the reply]`; one lease, one slot, one DMA map.

## Decision
Option 3, five header-only portable libraries, each depending on `core`, `buffer`,
`coro`, `time` and `async-io` (GPIO, for its edge awaiter and cancel token), never on
`executor` (check-deps rule). The `serial-bus` library stays as the synchronous profile
for drivers that run to completion (the HAT's); a later adapter can present a synchronous
controller as an async one that completes at the next poll.

### Common to SPI, I²C, I²S and PWM
- **1.** A **controller** is the driver of one bus block. `attach(config)` (`open` for I²S)
  validates the configuration and returns a move-only **device** (channel, port) bound to
  one chip select, address or channel, or an error: `invalid_argument` (a malformed
  config), `unsupported` (one the controller cannot do: a mode, word size or rate), or
  `in_use` (that chip select, address or channel is already bound; destroying the binding
  frees it). The binding reports what the controller will actually do (`clock_hz()`).
- **2.** An operation is an awaiter of a per-library `completion { result<void> status;
  std::uint32_t transferred; vtr::lease buffer; }`. `transferred` is the bytes of the
  message moved before the end (all of them on success), so an I²C write refused at its
  third byte says so. I²S's adds `discontinuity`; PWM's apply moves no buffer and
  completes with `result<waveform>`.
- **3.** Per-library error enums (decision 0036: errors per semantic layer). Every one has
  `canceled`, `invalid_argument`, `unsupported`, `in_use`, `no_buffer_space` (the
  controller's queue is full), `timeout` (the controller did not finish within its own
  bound: every wait on a device register is bounded) and `fault` (a controller failure:
  overrun, DMA error).
- **4.** Requests the controller would refuse are refused before the bus moves, with the lease
  returned unchanged. A controller serializes its devices' operations in submission
  order. Cancellation of a queued operation completes it `canceled` with nothing on the
  bus; of one in progress, it may stop at a word (frame, period) boundary and report
  `canceled` with what was transferred, or finish; either way the lease comes back only at
  terminal completion. Completions are delivered from the controller's `poll()`.

### GPIO
- **5.** Pins are values whose index is `static_index<N>` (an empty type: `[[no_unique_address]]`
  makes it free, and every offset and mask is a constant) or `dynamic_index` (one
  `uint32_t`: the offset and mask are computed from it). `bank_bit<Index, PinsPerWord,
  BitsPerPin>` does that arithmetic for drivers, and `mmio_pin<Bus, Layout, Index>` is the
  pin of the common set/clear/level register layout (BCM2835 GPSET/GPCLR/GPLEV; the
  RP2350's SIO): over `regs::fixed_mmio_bus` a static pin's write is one store of a
  constant to a constant address (`gpio_asm_check`).
- **6.** Concepts: `digital_input` (`read()`), `digital_output` (`write(bool)`), `toggle_output`
  (`toggle()`, an output that can toggle without a read-modify-write: the BCM2835 has no
  toggle register, so its pins are not one), `edge_input` (`arm(edge)`, `disarm()`,
  `wait_edge(token)`), `pin_mux` (`select(pin, function)`), `pad_control`
  (`configure_pad(pin, pad_config)`: pull, drive, slew, Schmitt, each "leave as is" or
  a value; one the pin cannot do is `unsupported` and changes nothing).
- **7.** Claims (decision 0036's resources): `claims<Count>` hands out each pin once.
  `claim_static<N...>()` checks at compile time that the pins are in range and distinct
  and at run time that none is taken (all or nothing); `claim(n)` checks both at run
  time. A bank's `take_output<N>()` and `take_output(n)` (inputs alike) claim through it. A claim costs one bit
  store when it is made, nothing on access.
- **8.** Edges: an armed pin latches every edge; `wait_edge` completes with the edges seen and
  their count since the last wait, so an edge between two waits is not lost and a burst
  coalesces into one completion. One waiter a pin (a second is `busy`). The waiter is an
  intrusive registration in the pin's `edge_latch`, removed by its destructor: no lock is
  held across `co_await`. The driver's interrupt handler only raises its
  `exec::interrupt_source` line; the driver's `poll()` reads and acknowledges the status
  and calls `edge_latch::deliver`.

### SPI
`device_config`: chip select and its polarity, mode (CPOL, CPHA), bit order, word size
(1 to 32 bits; stored in 1, 2 or 4 little-endian bytes; bits above the word size are not
sent and read as zero), duplex (`full`, or `half`: one data line, so an `exchange`
segment is refused), the device's highest clock (the controller runs at the fastest rate
it can at or below it), the fill word clocked out during reads, and the chip-select
setup, hold and idle times (ns). A transaction asserts the chip select once for all its
segments and releases it after the hold time; two transactions are separated by at least
the idle time.

### I²C
`address` is 7-bit (0x08 to 0x77) or 10-bit. A transaction is START, then for each
segment (re)START with the address and direction, its bytes (a read segment's last byte
not acknowledged), then STOP: segments after the first are repeated STARTs. A single
zero-length write segment is an address probe. Errors: `nack_address`, `nack_data`
(`transferred` says which byte), `arbitration_lost` (the controller stopped driving; the
caller may retry), `clock_stretch_timeout` (a target held SCL low longer than the
controller's bound), `bus_stuck` (SDA or SCL low before START and recovery, nine clocks
and a STOP, did not free it; nothing was sent. Or low after the STOP, on a controller that
looks: decision 0243).

### I²S
`stream_config`: frame rate, channels (slots a frame), sample and slot bits, format
(I²S, left- and right-justified, DSP A and B), role (clock controller or target).
Samples are 2 or 4 little-endian bytes, right-aligned. `write(lease)` queues frames to
play and `read(lease, frames)` frames to capture; queued buffers are clocked back to
back. When the transmit queue runs dry the controller sends silence and the next write's
completion says `discontinuity`; captured frames with no read queued are dropped and
the next read says so; both are counted. `stop()` ends the stream: pending operations
complete `stopped`.

### PWM
A channel's `waveform`: period and duty (ns), polarity, enabled. `apply(waveform)`
completes when the new waveform is in effect, at the first period boundary after the
driver loaded it (no runt or stretched period; at once from a disabled channel), with the
waveform the hardware produces (quantized to its counter); `quantize` says what that
would be without applying it. An apply made while one is pending supersedes it
(`superseded`, never in effect). A canceled apply restores the waveform in effect and
completes `canceled` once the restore is loaded, unless the boundary came first, when it
completes with its waveform: the result says what happened (what a driver may do once it
has written registers: the amendment "a written PWM apply"). Drivers share
`pwm::update_slot`, which keeps the requested, loaded and in-effect waveforms and decides
each waiting apply from what the driver's poll reports (loaded, boundary, failed).

### Contract suites and simulated implementations
Each library has `vtr/<name>/testing/contract.hpp`: coroutine cases with a fixture that
gives the device and an observation of the other side (the bits on the SPI wire as the
target saw them, the I²C target's view, the samples on the I²S wire, the PWM output's
edges, a GPIO pin's external level), plus optional fault hooks (an injected NACK,
timeout, stuck bus, underrun) whose cases pass without checking when the fixture has none.
Each has `vtr/<name>/sim.hpp`: a freestanding simulated controller with virtual time,
fixed capacity, byte-level targets (`spi::sim::target`, `i2c::sim::target`, the register
models of device drivers) and fault injection, passing its suite. The no-OS
implementations come with the BCM2835 and RP1 drivers of 13f, which must pass the same
suites against their register models; the Linux implementations (spidev, i2c-dev, the
GPIO character device) are not planned before a composition needs them, so each concept
stays `partial: one implementation (simulated)` until the drivers land.

## Consequences
- A driver of 13f or 13c is written against `spi::device`, `i2c::device`, `gpio::*` and
  its contract suite from the start; its register-model test fixture is the evidence.
- Five more components to release and gate. A composition selecting one bus links its
  headers only (the `<name>_footprint` gates).
- The synchronous `serial-bus` and the async `spi`/`i2c` coexist; the HAT's drivers are
  not ported. Revisit when a driver needs both.
- Not offered (each listed in its README): SPI dual and quad I/O, I²C target mode,
  SMBus PEC and block transfers, the general call, I²S multiple data lines, PWM capture,
  GPIO level interrupts (edges only), open-drain emulation in the portable layer.

## Evidence
- `gpio_test`, `spi_test`, `i2c_test`, `i2s_test`, `pwm_test`: each simulated
  implementation passes its contract suite, and its faults are tested.
- `gpio_asm_check`: a static pin's write over `regs::fixed_mmio_bus` is one `mov` to a
  constant address; a dynamic pin's computes its word and bit.

## Amendment (auto-accepted, 2026-12-23): a written PWM apply
The BCM2835's and RP1's drivers wrote nothing back when an apply was canceled after its
registers were written, though "PWM" above promises the old waveform. What they did was
worse than a late cancel: the apply completed with its waveform at the boundary, and then
the old waveform was loaded after all, so the result was false a period later. On the
BCM2835 an apply canceled between its two register writes completed `canceled` with one of
them in effect.

- **The rule that stays**: the result says what happened, and the output stays that way
  until the next apply.
- **Past withdrawing**: from the first register a driver writes for an apply, it may take
  the apply as past withdrawing. A cancel is then ignored, a newer apply waits behind it
  instead of superseding it, and it completes with its waveform or with the error that kept
  the hardware from taking it. It never completes `canceled` or `superseded`.
- **A driver says so** with `update_slot::commit()` before that write; the slot then holds
  `target()` still until `boundary()` or `fail()`, and a boundary that passes before
  `written()` decides nothing. A driver that can take a loaded waveform back leaves it out,
  and restores as before. A restore that a boundary overtakes is dropped.
- **Contract**: two cases, a cancel after the load and an apply canceled behind a loaded
  one, each looked at again after more than a period. The BCM2835's and RP1's drivers and
  the simulated controller pass them, the last both ways (`sim::options::commits`).
- **Cost**: two flags in a slot, in what was padding.

Not chosen: writing the old values back. It is right only where the block takes a new value
at the period's end; the BCM2835's manual does not say that it does (decision 0216), and
with two registers a restore can itself be cut in half by the boundary.

## Amendment (auto-accepted, 2026-12-23): `level_input`
RP1's bank had a wait for a level that `edge_input` cannot express (decision 0097 item 8),
and the BCM2835 can detect levels too (GPHEN, GPLEN). The GPIO concepts gain one more:

- **`level_input`**: a `digital_input` with `wait_level(level, token)`, a one-shot wait. It
  completes at once when the pin is at the level; else the level's interrupt is on only
  while the task waits, and is off before the task runs, so a level that holds cannot keep
  a single core in its interrupt. Errors: `busy` (a second waiter on the pin), `canceled`,
  `disarmed` (the pin was given back), `fault`, and `unsupported`. A pulse that ended
  before the driver's poll leaves the wait waiting: a wait that must not miss one uses
  edges.
- **The shared part** is `vtr/gpio/level.hpp`: the awaiter and one intrusive list of the
  tasks that wait, a pointer in the bank rather than a pointer a pin. A driver provides
  four calls: the list, the pin's level now, and the interrupt on and off.
- **A level wait and edges on one pin**: RP1 has a status bit for each kind and allows
  both. The BCM2835 has one bit in GPEDS for both, so an armed pin refuses a level wait and
  a waited pin refuses `arm`, both with `unsupported`; the concept allows the refusal.
- **Cost**: none for a bank that does not ask. On the BCM2835 it is a template argument
  (`Levels`), off by default; on RP1 it comes with `Edges`.
- **Contract**: four cases in the GPIO suite, run by the simulated bank, RP1's and the
  BCM2835's.

Not chosen: a level interrupt that stays on and delivers at each poll, which holds the
core while the level lasts; and emulating the wait with `edge_input`, which needs the
caller to arm, read and re-check in the right order, and fails on a pin another task has
armed. This replaces "GPIO level interrupts (edges only)" under Consequences.
