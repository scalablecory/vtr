# designware

Status: experimental (0.1.0). Decisions 0088 and 0098.

Names: target `vtr::designware`, include `<vtr/designware/...>`, namespace
`vtr::designware`.

Drivers for the Synopsys DesignWare APB bus blocks that several SoCs carry: DW_apb_i2c as
decision 0088's I²C controller and DW_apb_ssi as its SPI controller, each over any
`regs::bus`. A platform or chip driver (RP1's `i2c_block` and `spi_block`) supplies the
registers, the block's clock rate and its interrupt; nothing here names a chip. The
register map and SCL counts are also what the RP2350's synchronous `i2c_master` uses.

- I²C master, 7-bit addresses, standard and fast mode (fast plus where the board allows),
  repeated START, probes; transfers of any length through the 32-entry FIFOs, polled or by
  interrupt.
- I²C failures as values: NAK on the address and on data (with the bytes that moved, from
  TX_FLUSH_CNT), arbitration loss, a stretch past a bounded time, a stalled block, and a
  bus clear (nine SCL pulses and a STOP through recovery lines) when SDA is held low.
- SPI master, modes 0 to 3, words of 4 to 32 bits, the block's own chip selects (one FIFO
  burst) and GPIO chip selects (any length, setup, hold and idle times, either polarity).
- Every wait has a bound in time; a dropped link (all ones) is fault.
- Register models of both blocks, a virtual clock and a drive loop for tests.

API: `vtr/designware/i2c.hpp` (`i2c_controller`, `i2c_config`, `bus_recovery`),
`vtr/designware/i2c_bus.hpp` (`i2c_regs`, `i2c_timing_for`, `decode_abort`,
`decode_comp_param_1`, `i2c_lines`, `no_lines`), `vtr/designware/ssi.hpp`
(`ssi_controller`, `ssi_config`, `ssi_divider`, `ssi_chip_selects`, `no_gpio_selects`),
`vtr/designware/testing/` (`i2c_model`, `ssi_model`, `vclock`, `drive`).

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
4.10 (DW_apb_ssi v4.01a, its registers in 4.10.13), Raspberry Pi *RP1 Peripherals* 3.5
and 3.6 (the instances RP1 carries), NXP UM10204 rev. 7 (I²C timing; 3.1.16 bus clear).

Untrusted input: the blocks' status registers (IC_RAW_INTR_STAT, IC_TX_ABRT_SOURCE, the
FIFO levels, IC_COMP_PARAM_1; RISR, RXFLR, TXFLR, SR), read as a device answers them;
fuzzed by `designware_fuzz`.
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
- `include/vtr/designware/detail/op_queue.hpp`: the controllers' submission queue.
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
- `tests/mutations.json`: the mutations `designware_i2c_test` and `designware_ssi_test`
  kill.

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

### Errors
Every operation returns `i2c::result` or `spi::result` (decision 0096 item 4 until 13j's
E6). `start`: `invalid_argument` for a config `valid()` refuses, `fault` for another
block or a dropped link. `attach`: `invalid_argument`, `unsupported` (10-bit addresses, a
rate the counts cannot reach; LSB first, half duplex, words below 4 or past the block, an
active-high or slow native select), `in_use`, `no_buffer_space`, `fault` before `start`.
A transfer's completion: I²C `nack_address`, `nack_data`, `arbitration_lost`,
`clock_stretch_timeout`, `timeout`, `bus_stuck` (outcomes the peer or the bus chooses,
class 2), `fault` (a dropped link), `canceled`; SPI `unsupported` (a native select past the
FIFO, refused before the bus moves), `timeout`, `fault` (RXOI or a dropped link),
`canceled`. Each carries the bytes known to have moved; the block is left disabled and its
select released.

## Limits and frames
- `Depth` queued transfers (8) and, for I²C, `Devices` bound addresses (8); SPI chip
  selects up to 32 (16 native).
- I²C: `stretch_bound` (25 ms) without progress before an ABORT, `enable_bound` (1 ms) for
  IC_ENABLE_STATUS, a transaction's deadline twice its bus time plus the stretch bound and
  `slack`; a bus clear of nine pulses at the bus rate's half period (at least 5 µs).
- SPI: a deadline of twice the bus time plus the select times and `slack`; a native select
  carries at most the FIFO depth in words.
- No coroutines of their own: the awaiters live in the caller's frame.

## Known hazards
- **The I²C recovery lines need the pins' pads.** Without lines (`no_lines`) a stuck SDA
  reads as `arbitration_lost` and a held SCL as `timeout` every time, and nothing frees it.
- **SDA held low before START** is taken as the block reporting arbitration lost on the
  address (unverified: Linux i2c-designware's behaviour); the bus clear follows.
- **A native SPI select drops if the FIFO runs dry** (the block's SS_n follows its TX
  FIFO): the driver refuses such transfers, but a GPIO select is the only way past the FIFO.
- **With GPIO selects, SS_n 0 still toggles**: its pin must not be routed to a device.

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

## Not supported
- I²C: 10-bit addresses and high speed (`unsupported` at attach), target mode, SMBus
  features, general call and START bytes, DMA.
- SPI: LSB first, half duplex (3-wire), words below 4 bits (`unsupported` at attach), dual
  and quad I/O, TI SSP and Microwire frames, target mode, DMA, the RX sample delay.
- Stopping a transfer mid-way on cancel: it finishes.

## Verification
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
  the FIFO, TX and RX FIFOs of different depths, a FIFO running dry, setup, hold and idle times, active high; 4 and 32-bit words;
  a dropped link.
- Through RP1's endpoint: `rp1_i2c_test` and `rp1_spi_test` (`hal/rp1`).
- `designware_fuzz`: hostile status registers; every transfer ends within its bound.
- Mutations: `tests/mutations.json` (`tools/mutate.py --spec`).

## Benchmarks
See `designware_bench` (a 32-byte I²C write and a 64-word SPI exchange, polled, over the
models). First numbers: not taken on a quiet machine (another build-heavy agent running).
