# designware

Status: experimental (0.2.0). Decisions 0088 and 0098.

Names: target `vtr::designware`, include `<vtr/designware/...>`, namespace
`vtr::designware`.

Drivers for the Synopsys DesignWare APB bus blocks that several SoCs carry: DW_apb_i2c as
decision 0088's I²C controller, DW_apb_ssi as its SPI controller and DW_apb_i2s as its I²S
controller, each over any `regs::bus`. A platform or chip driver (RP1's `i2c_block`,
`spi_block` and `i2s_block`) supplies the registers, the block's clock rate and its
interrupt; nothing here names a chip. The register map and SCL counts are also what the
RP2350's synchronous `i2c_master` uses.

- I²C master, 7-bit addresses, standard and fast mode (fast plus where the board allows),
  repeated START, probes; transfers of any length through the 32-entry FIFOs, polled or by
  interrupt.
- I²C failures as values: NAK on the address and on data (with the bytes that moved, from
  TX_FLUSH_CNT), arbitration loss, a stretch past a bounded time, a stalled block, and a
  bus clear (nine SCL pulses and a STOP through recovery lines) when SDA is held low.
- SPI master, modes 0 to 3, words of 4 to 32 bits, the block's own chip selects (one FIFO
  burst) and GPIO chip selects (any length, setup, hold and idle times, either polarity).
- I²S stereo stream on channel 0, the I²S format, 16-, 24- and 32-bit samples in 16-, 24-
  or 32-bit slots; the controller role on a master build, the target role on a slave one;
  the FIFOs by interrupt or by poll; underruns and overruns reported and counted.
- Every wait has a bound in time; a dropped link (all ones) is fault.
- Register models of the three blocks, a virtual clock and a drive loop for tests.

API: `vtr/designware/i2c.hpp` (`i2c_controller`, `i2c_config`, `bus_recovery`),
`vtr/designware/i2c_bus.hpp` (`i2c_regs`, `i2c_timing_for`, `decode_abort`,
`decode_comp_param_1`, `i2c_lines`, `no_lines`), `vtr/designware/ssi.hpp`
(`ssi_controller`, `ssi_config`, `ssi_divider`, `ssi_chip_selects`, `no_gpio_selects`),
`vtr/designware/i2s.hpp` (`i2s_controller`, `i2s_config`, `i2s_stats`, `i2s_build`,
`i2s_regs`), `vtr/designware/testing/` (`i2c_model`, `ssi_model`, `i2s_model`, `vclock`,
`drive`).

```cpp
designware::i2c_controller<Bus, Clock, Lines> i2c(bus, clock, {.clock_hz = 200'000'000,
                                                                .max_hz = 400'000}, lines);
i2c.start();                                           // checks IC_COMP_TYPE, reads the FIFOs
auto sensor = i2c.attach({i2c::address::seven(0x48), 400'000});
auto c = co_await sensor->transfer(std::move(lease), i2c::message::write_read(1, 2));
// the event loop calls i2c.poll() on the block's interrupt or at i2c.next_due()
```

Example: `examples/designware_example.cpp` (a write-then-read over the I²C model).

Standards: RP2350 datasheet 12.2 (DW_apb_i2c, its registers in 12.2.17), RP2040 datasheet
4.10 (DW_apb_ssi v4.01a, its registers in 4.10.13), Raspberry Pi *RP1 Peripherals* 3.5,
3.6 and 3.7 (the instances RP1 carries), NXP UM10204 rev. 7 (I²C timing; 3.1.16 bus clear).
DW_apb_i2s has no public register list: its offsets and fields are read from the behaviour
of Linux's sound/soc/dwc driver, every one marked `unverified:`.

Untrusted input: the blocks' status registers (IC_RAW_INTR_STAT, IC_TX_ABRT_SOURCE, the
FIFO levels, IC_COMP_PARAM_1; RISR, RXFLR, TXFLR, SR; ISR, ROR, TOR, LRBR, RRBR), read as a
device answers them; fuzzed by `designware_fuzz`.
Footprint gate: `designware_footprint`

## Files
- `include/vtr/designware/i2c_bus.hpp`: DW_apb_i2c's register map, the SCL counts, the
  abort and component-parameter decoders, the recovery lines' concept.
- `include/vtr/designware/i2c.hpp`: the I²C controller, its config and stats, the bus
  clear stepper.
- `include/vtr/designware/detail/i2c.hpp`: their template bodies.
- `include/vtr/designware/ssi.hpp`: DW_apb_ssi's register map, the divider, the chip-select
  concept, the SPI controller, its config and stats.
- `include/vtr/designware/detail/ssi.hpp`: its template bodies.
- `include/vtr/designware/i2s.hpp`: DW_apb_i2s's register map, the I²S controller, its
  config, stats and build.
- `include/vtr/designware/detail/i2s.hpp`: its template bodies.
- `include/vtr/designware/testing/i2s_model.hpp`: DW_apb_i2s's register model with its frame
  clock, sink and source in virtual time, fault switches.
- `include/vtr/designware/detail/i2s_model.hpp`: `i2s_model`'s frame clock, register access
  and bus.
- `include/vtr/designware/testing/i2c_model.hpp`: DW_apb_i2c's register model with the bus
  and its targets in virtual time (its header says what is modelled; fault switches).
- `include/vtr/designware/testing/ssi_model.hpp`: DW_apb_ssi's register model, native and
  GPIO chip selects, fault switches.
- `include/vtr/designware/detail/i2c_model.hpp`: `i2c_model`'s register access and bus.
- `include/vtr/designware/detail/ssi_model.hpp`: `ssi_model`'s register access and bus.
- `include/vtr/designware/testing/vclock.hpp`: the models' virtual clock.
- `include/vtr/designware/testing/drive.hpp`: runs a task against a controller and a model,
  polled or by interrupt, counting the polls.
- `fuzz/designware_seeds.py`: writes `fuzz/corpus/`.
- `tests/README.md`: what each test covers.
- `tests/mutations.json`: the mutations `designware_i2c_test`, `designware_ssi_test` and
  `designware_i2s_test` kill.

## Ownership, interrupts, allocation
Nothing is allocated. A controller holds its bus, a reference to the clock (which must
outlive it) and its lines or chip selects; it is neither copied nor moved, as its devices
point at it. A transfer's lease is held in its op slot from submission to completion
(`Depth` slots, 8 by default); an abandoned transfer runs to its end or its bound and its
lease goes back then. Cancellation before the transfer starts completes it as `canceled`;
once on the bus it finishes (the bytes cannot be taken back). The block's interrupt line
only wakes the loop: `poll()` reads the block, moves the transfer and completes it, on the
core that owns the controller. With `interrupts` the controller writes the masks for what
it waits on and masks everything when idle.

The I²S controller is the exception to "a transfer finishes": its port is a stream. A
write's or read's lease is held from submission to completion like the others; a write
partly in the FIFO stops there on cancel and completes when that much has played, a
filling read completes with its frames. The port is move-only and points at the
controller; destroying it stops the stream and closes the port.

### Errors
Every operation returns `i2c::result` or `spi::result` (decision 0096 item 4 until 13j's
E8). `start`: `invalid_argument` for a config `valid()` refuses, `fault` for another
block or a dropped link. `attach`: `invalid_argument`, `unsupported` (10-bit addresses, a
rate the counts cannot reach; LSB first, half duplex, words below 4 or past the block, an
active-high or slow native select), `in_use`, `no_buffer_space`, `fault` before `start`.
A transfer's completion: I²C `nack_address`, `nack_data`, `arbitration_lost`,
`clock_stretch_timeout`, `timeout`, `bus_stuck` (outcomes the peer or the bus chooses,
class 2), `fault` (a dropped link), `canceled`; SPI `unsupported` (a native select past the
FIFO, refused before the bus moves), `timeout`, `fault` (RXOI or a dropped link),
`canceled`. Each carries the bytes known to have moved; the block is left disabled and its
select released.

I²S (`i2s::result`): `start` is `invalid_argument` (a negative slack), `in_use` (the port is
open), `fault` (a COMP_PARAM of all ones, a block with neither direction, words under 16
bits, an APB under 32). `open`: `invalid_argument` (`i2s::check_config`), `fault` before
`start`, `unsupported` (another format; samples or slots other than 16, 24 or 32 bits or
past the block's words; the role the block was not built for; a rate the bit clock misses
by more than `rate_tolerance_ppm`, or no `clock_hz`), `in_use`. An operation: refusals
`invalid_argument`, `unsupported` (a direction the block lacks), `no_buffer_space`;
completions `stopped`, `canceled`, `timeout` (no progress within the bound: no clock),
`fault` (TXFO, or ISR all ones). Gaps are not errors: `discontinuity`, and
`i2s_stats::underruns` and `overruns`.

## Limits and frames
- `Depth` queued transfers (8) and, for I²C, `Devices` bound addresses (8); SPI chip
  selects up to 32 (16 native).
- I²C: `stretch_bound` (25 ms) without progress before an ABORT, `enable_bound` (1 ms) for
  IC_ENABLE_STATUS, a transaction's deadline twice its bus time plus the stretch bound and
  `slack`; a bus clear of nine pulses at the bus rate's half period (at least 5 µs).
- SPI: a deadline of twice the bus time plus the select times and `slack`; a native select
  carries at most the FIFO depth in words.
- I²S: `Depth` queued writes and `Depth` queued reads (8 each); a direction's bound is the
  FIFO's frames (writes) or a chunk's (reads) plus two, at the frame rate, plus `slack`
  (10 ms), renewed on each progress; polled, poll() is due every half chunk (8 frames on a
  16-entry FIFO: 83 µs at 48 kHz), or every frame while the last write drains.
- No coroutines of their own: the awaiters live in the caller's frame.

## Known hazards
- **The I²C recovery lines need the pins' pads.** Without lines (`no_lines`) a stuck SDA
  reads as `arbitration_lost` and a held SCL as `timeout` every time, and nothing frees it.
- **SDA held low before START** is taken as the block reporting arbitration lost on the
  address (unverified: Linux i2c-designware's behaviour); the bus clear follows.
- **A native SPI select drops if the FIFO runs dry** (the block's SS_n follows its TX
  FIFO): the driver refuses such transfers, but a GPIO select is the only way past the FIFO.
- **With GPIO selects, SS_n 0 still toggles**: its pin must not be routed to a device.
- **I²S gaps are measured from when poll() saw the FIFO empty.** Polled, that is up to a
  frame late, so a gap under one frame may go unreported; by interrupt it is exact to the
  interrupt's latency. Keep two writes queued for a stream without gaps.
- **The I²S bit clock is the block's input.** DW_apb_i2s divides nothing: the composition
  sets i2s_sclk (RP1's clk_i2s) to 2 x slot bits x the frame rate before open.

### To verify on hardware
The readings the models take where the documents are silent (each `unverified:` in the
headers; phase 15 on a Pi 5):
- DW_apb_ssi's FIFO depth found by TXFTLR and RXFTLR keeping their value for a write at or
  above the depth (Linux spi-dw-core's probe).
- DFS_32 in CTRLR0 20:16 with 3:0 not taking a write, versus DFS in 3:0 (Linux spi-dw-core).
- Words written with SER clear held until SER selects a line, then sent in one burst.
- SS_n released when the TX FIFO empties, on RP1's v4.02a as 4.10 describes for v4.01a.
- SDA held low at a START seen as ARB_LOST in IC_TX_ABRT_SOURCE.
- TX_FLUSH_CNT counting every command dropped by an abort, those written after it while
  the FIFO is held flushed included.
- IC_COMP_PARAM_1 reading RP1's 32-entry FIFOs (3.5 gives the depth, not the register).
- DW_apb_i2s: every offset and field in `i2s_regs` (Linux sound/soc/dwc/local.h), and that
  COMP_PARAM_1 reads RP1's I2S0 as a master build and I2S1 and I2S2 as slave builds with
  16-entry FIFOs of 32-bit words (3.7).
- DW_apb_i2s: LTHR then RTHR pushing one stereo FIFO entry, LRBR then RRBR popping one; the
  FIFO accepting writes with IER and TER set before ITER; TXFE meaning the TX FIFO at or
  below TFCR and RXDA the RX FIFO above RFCR; TFCR and RFCR taking a new value while the
  channel runs; ISR showing status whatever IMR masks.
- DW_apb_i2s: a word's sample in its low WLEN bits, and silence (zero samples) played when
  the TX FIFO is empty; RXFFR and TXFFR flushing while the block runs.

## Not supported
- I²C: 10-bit addresses and high speed (`unsupported` at attach), target mode, SMBus
  features, general call and START bytes, DMA.
- SPI: LSB first, half duplex (3-wire), words below 4 bits (`unsupported` at attach), dual
  and quad I/O, TI SSP and Microwire frames, target mode, DMA, the RX sample delay.
- Stopping an I²C or SPI transfer mid-way on cancel: it finishes.
- I²S: the left-justified, right-justified and DSP formats (`unsupported` at open),
  channels 1 to 3 of the block (TDM over more data lines), WLEN 12 and 20, SCLKG clock
  gating, DMA.

## Verification
Per-test detail is in `tests/README.md`.
- `designware_i2c_test` (19 cases): the I²C contract polled, by interrupt and without
  lines; the SCL counts; refusals; transfers past the FIFOs; NAKs, stretches, the bus clear.
- `designware_ssi_test` (16 cases): the SPI contract on native and GPIO selects, polled and
  by interrupt; the probes and divider; past the FIFO; select timing; word sizes.
- `designware_i2s_test` (21 cases): the I²S contract polled and by interrupt; the build and
  refusals; widths; streams past the FIFO, also polled only at next_due(); gaps reported and
  counted; cancels; stop; the target role; TXFO; a dropped link; the interrupt mask.
- Through RP1's endpoint: `rp1_i2c_test`, `rp1_spi_test` and `rp1_i2s_test` (`hal/rp1`).
- `designware_fuzz`: hostile status registers; every transfer and stream operation ends
  within its bound.
- Mutations: `tests/mutations.json` (`tools/mutate.py --spec`).

## Benchmarks
See `designware_bench` (a 32-byte I²C write and a 64-word SPI exchange, polled, over the
models). First numbers: not taken on a quiet machine (another build-heavy agent running).
