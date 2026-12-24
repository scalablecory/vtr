# designware

Status: experimental (0.3.0). Decisions 0088, 0095 and 0098.

Names: target `vtr::designware`, include `<vtr/designware/...>`, namespace
`vtr::designware`.

Drivers for the Synopsys DesignWare bus blocks that several SoCs carry: DW_apb_i2c as
decision 0088's I²C controller, DW_apb_ssi as its SPI controller, DW_apb_i2s as its I²S
controller, and the DW_axi_dmac DMA controller, each over any `regs::bus`. A platform or
chip driver (RP1's `i2c_block`, `spi_block`, `i2s_block` and `dma_block`) supplies the
registers, the block's clock rate, its interrupt and the DMA domain; nothing here names a
chip. The register map and SCL counts are also what the RP2350's synchronous `i2c_master`
uses.

How to use it, from a first program on: [`USAGE.md`](USAGE.md).

- I²C master, 7-bit addresses, standard and fast mode (fast plus where the board allows),
  repeated START, probes; transfers of any length through the FIFOs, whose depth the block
  tells or `i2c_config::fifo_depth` gives (RP2040, RP2350); polled or by interrupt.
- I²C failures as values: NAK on the address and on data (with the bytes that moved, from
  TX_FLUSH_CNT), arbitration loss, a stretch past a bounded time, a stalled block, and a
  bus clear (nine SCL pulses and a STOP through recovery lines) when SDA is held low.
- SPI master, modes 0 to 3, words of 4 to 32 bits, the block's own chip selects (one FIFO
  burst, or any length over DMA) and GPIO chip selects (any length, setup, hold and idle
  times, either polarity).
- DMA (DW_axi_dmac): channels claimed once, linked-list transfers memory to memory and
  to or from a peripheral paced by its handshake, completion by interrupt or by poll,
  errors, stops and a dropped link as values, generation-checked tickets, a channel that
  will not stop keeping its leases; a lease queue on one channel; SPI over two channels.
- I²S stereo stream on channel 0, the I²S format, 16-, 24- and 32-bit samples in 16-, 24-
  or 32-bit slots; the controller role on a master build, the target role on a slave one;
  the FIFOs by interrupt or by poll; underruns and overruns reported and counted.
- Every wait has a bound in time; a dropped link (all ones) is fault.
- Register models of the four blocks, a virtual clock, a drive loop and a lockstep of two
  models for tests.

API: `vtr/designware/i2c.hpp` (`i2c_controller`, `i2c_config`, `bus_recovery`),
`vtr/designware/i2c_bus.hpp` (`i2c_regs`, `i2c_timing_for`, `decode_abort`,
`decode_comp_param_1`, `i2c_lines`, `no_lines`), `vtr/designware/ssi.hpp`
(`ssi_controller`, `ssi_config`, `ssi_divider`, `ssi_chip_selects`, `no_gpio_selects`,
`ssi_dma`, `no_ssi_dma`), `vtr/designware/ssi_dma.hpp` (`ssi_axi_dma`, `ssi_dma_config`),
`vtr/designware/i2s.hpp` (`i2s_controller`, `i2s_config`, `i2s_stats`, `i2s_build`,
`i2s_regs`), `vtr/designware/axi_dmac.hpp` (`axi_dmac` and its `channel`,
`axi_dmac_config`, `dma_plan`, `dma_block`, `dma_status`, `dma_ticket`, `dma_error`,
`axi_lli`, `axi_regs`, `decode_intstatus`, `chain_progress`),
`vtr/designware/axi_dma_queue.hpp` (`axi_dma_queue`, `dma_peripheral`, `dma_completion`,
`dma_queue_config`), `vtr/designware/testing/` (`i2c_model`, `ssi_model`, `i2s_model`,
`axi_dmac_model`, `axi_port`, `dma_request`, `lockstep`, `vclock`, `drive`).

```cpp
designware::axi_dmac<Bus, Domain> dmac(bus, domain, {.interrupts = true});
if (!dmac.start())                                     // resets, enables DMAC_EN and INT_EN
  co_return;
auto ch = dmac.claim(0, items);                        // 64-byte aligned items the domain maps
designware::axi_dma_queue<decltype(dmac), Clock> q(std::move(*ch), clock);
auto c = co_await q.copy(std::move(src), std::move(dst));  // q.poll() on the line or next_due()
```

```cpp
designware::i2c_controller<Bus, Clock, Lines> i2c(bus, clock, {.clock_hz = 200'000'000,
                                                                .max_hz = 400'000}, lines);
if (!i2c.start())                                      // checks IC_COMP_TYPE, reads the FIFOs
  co_return;
auto sensor = i2c.attach({i2c::address::seven(0x48), 400'000});
auto c = co_await sensor->transfer(std::move(lease), i2c::message::write_read(1, 2));
// the event loop calls i2c.poll() on the block's interrupt or at i2c.next_due()
```

Examples: `examples/designware_freezer.cpp` (a thermometer over the I²C model, and a bus
that gets stuck), `examples/designware_two_sensors.cpp` (two on one bus, asked at once),
`examples/designware_freezer_pico2.cpp` (the first for an RP2350, compiled and not run),
`examples/designware_flash.cpp` (the SPI block's own select and a pin's).

Standards: RP2350 datasheet 12.2 (DW_apb_i2c, its registers in 12.2.17), RP2040 datasheet
4.10 (DW_apb_ssi v4.01a, its registers in 4.10.13, DMACR, DMATDLR and DMARDLR included),
Raspberry Pi *RP1 Peripherals* 2.3, 3.5, 3.6 and 3.7 (the instances RP1 carries), NXP
UM10204 rev. 7 (I²C timing; 3.1.16 bus clear). DW_apb_i2s and DW_axi_dmac have no public
register list: their offsets and fields are read from the behaviour of Linux's
sound/soc/dwc and dma/dw-axi-dmac drivers, every one marked `unverified:`.

Untrusted input: the blocks' status registers (IC_RAW_INTR_STAT, IC_TX_ABRT_SOURCE, the
FIFO levels, IC_COMP_PARAM_1; RISR, RXFLR, TXFLR, SR; ISR, ROR, TOR, LRBR, RRBR; the DMAC's
CH_INTSTATUS, CHEN, CH_STATUS) and the linked-list items the DMA engine writes back, read as
a device answers them; fuzzed by `designware_fuzz`.
Footprint gate: `designware_footprint`

## Files
- `include/vtr/designware/i2c_bus.hpp`: DW_apb_i2c's register map, the SCL counts, the
  abort and component-parameter decoders, the recovery lines' concept.
- `include/vtr/designware/i2c.hpp`: the I²C controller, its config and stats, the bus
  clear stepper.
- `include/vtr/designware/detail/i2c.hpp`: their template bodies.
- `include/vtr/designware/ssi.hpp`: DW_apb_ssi's register map, the divider, the chip-select
  and DMA-path concepts, the SPI controller, its config and stats.
- `include/vtr/designware/detail/ssi.hpp`: its template bodies, the DMA path's included.
- `include/vtr/designware/ssi_dma.hpp`: `ssi_axi_dma`, the SPI controller's DMA path on two
  DW_axi_dmac channels.
- `include/vtr/designware/axi_dmac.hpp`: DW_axi_dmac's register map, the item layout, the
  decoders, the controller and its channels.
- `include/vtr/designware/detail/axi_dmac.hpp`: the controller's template bodies.
- `include/vtr/designware/axi_dma_queue.hpp`: the lease queue on one channel.
- `include/vtr/designware/testing/axi_dmac_model.hpp`: DW_axi_dmac's register model, its
  port to memory and handshakes, fault switches.
- `include/vtr/designware/detail/axi_dmac_model.hpp`: `axi_dmac_model`'s channels and
  register access.
- `include/vtr/designware/testing/handshake.hpp`: the handshake request the models raise.
- `include/vtr/designware/testing/lockstep.hpp`: two models in one virtual time.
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
- `tests/mutations.json`: the mutations the component's tests kill.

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

### DMA
`axi_dmac` is neither copied nor moved (its channels point at it); it holds the bus, a
reference to the domain (which must outlive it) and per channel the claimed items, which
the domain maps statically at claim. A channel is move-only and releases on destruction,
stopping what runs. `begin` maps the used items both ways for the transfer and returns a
ticket (channel, generation); `check` and `stop` refuse a ticket of another generation
(`stale`) and never touch the transfer that followed. The caller owns the buffers: it
reuses one only after `check` or `stop` reports a terminal state, and a `failed` state
with the channel `wedged()` means the engine may still write it, so it is never reused.
The queue holds each lease in its op slot, maps it per transfer and unmaps it after the
end; a cancel stops the transfer and completes `canceled` with what moved; on a wedged
channel the waiter learns `fault` and the leases stay in the slot (still mapped) as long as
the queue lives. The SPI controller's DMA path is the same with the transaction's lease.
Ordering (decision 0095): `dma_wmb` before CHEN's enable, `dma_rmb` after the end and
before the written-back items are read.

### Errors
Every operation returns `i2c::result` or `spi::result` (decision 0096 item 4 until 13j's
E8). `start`: `in_use` while a transfer is queued or running, which goes on undisturbed;
`invalid_argument` for a config `valid()` refuses, `fault` for another block, an I²C block
that does not tell its FIFO depth when the config does not either, or a dropped link.
After `invalid_argument` and `fault` the controller is not started, and its bound devices'
transfers fail at once with `fault` until a `start` succeeds. `attach`:
`invalid_argument`, `unsupported` (10-bit addresses, a rate the counts cannot reach; LSB
first, half duplex, words below 4 or past the block, an active-high or slow native
select), `in_use`, `no_buffer_space`, `fault` before `start`. A transfer's completion: I²C
`nack_address`, `nack_data`, `arbitration_lost`, `clock_stretch_timeout`, `timeout`,
`bus_stuck` (outcomes the peer or the bus chooses, class 2), `fault` (a dropped link),
`canceled`; SPI `unsupported` (a native select past the FIFO, refused before the bus
moves), `timeout`, `fault` (RXOI or a dropped link), `canceled`. Each carries the bytes
known to have moved; the block is left disabled and its select released.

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

DMA (`dma_result`, `dma_error`): `start` is `invalid_argument` (a config `valid()`
refuses), `busy` (a channel claimed), `fault` (COMPVER all ones, a reset that does not
end). `claim`: `not_started`, `in_use`, `invalid_argument` (no items, misaligned),
`unaddressable`. `begin`: `busy`, `fault` (wedged), `invalid_argument` (no blocks, an empty
block), `unsupported` (a width, burst, priority, handshake or alignment the engine does not
take, more items than claimed), `unaddressable`. A transfer ends `done`, `failed` with
`fault` (an engine error bit, a dropped link, a channel that would not stop), or `stopped`.
The queue refuses every transfer as `invalid_argument` while its config is not `valid()`,
and adds `timeout` (the bound: the size at `min_bytes_per_second` plus `slack`) and
`canceled`. SPI over DMA: a chain's error is `fault`; a transaction the path refuses runs
through the FIFO where it fits, and is `unsupported` on a native select past the FIFO
(`fault` once a channel is wedged).

## Limits and frames
- `Depth` queued transfers (8) and, for I²C, `Devices` bound addresses (8); SPI chip
  selects up to 32 (16 native).
- I²C: `stretch_bound` (25 ms) without progress before an ABORT, `enable_bound` (1 ms) for
  IC_ENABLE_STATUS, a transaction's deadline twice its bus time plus the stretch bound and
  `slack`; a bus clear of nine pulses at the bus rate's half period (at least 5 µs).
- SPI: a deadline of twice the bus time plus the select times and `slack`; without DMA a
  native select carries at most the FIFO depth in words. Over DMA, a message's four
  segments are four blocks a direction; MSIZE 8 on a 32-entry FIFO, 4 on 16, else 1.
- DMA: 8 channels (`Channels`); an item moves at most `max_block_items` (4096) items of
  the width, a longer block is split across items, and a transfer takes at most the items
  claimed; `stop_polls` (1000) reads of CHEN for a disable, an abort or the reset; the
  queue holds `Depth` (4) transfers and polls every `poll_every` (100 µs) when polled.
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
  FIFO): without DMA the driver refuses such transfers; over DMA the engine must keep the
  FIFO fed, which a busy interconnect may not (a gap would split the transaction).
- **A wedged DMA channel keeps its leases for good**: the queue (or the SPI controller)
  holds them until it is destroyed, and the channel refuses every later transfer.
- **DMA memory must be coherent with the engine or mapped by the domain**: `axi_dmac` does
  its cache maintenance only through the domain's map and unmap.
- **A DMA destination needs whole cache lines** when the domain is not coherent
  (`machine::owns_dma_lines`): the queue refuses another one (`unsupported`), and an SPI
  read into one goes through the FIFO, which a native select has only up to its depth.
  `axi_dmac` itself does not look.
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
- CTRLR0's SSTE (bit 24, as the RP2040's block has it): the driver writes it 0, whatever it
  resets to, and SS_n then stays active between the words of a burst in modes 0 and 2.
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
- DW_axi_dmac: every offset and field in `axi_regs` (Linux dw-axi-dmac.h); RP1's build as
  the 8-channel CHEN layout with CFG2 (more than 16 handshakes); the abort bits in CHEN's
  high word; COMPVER's value; RESET clearing itself.
- DW_axi_dmac: the item layout (64 bytes, BLOCK_TS items less one); the engine clearing
  LLI_VALID in each item it finishes and CH_STATUS counting the items of the block it
  stopped in; DMA_TFR raised at the chain's end with CHEN's bit clear; a disable ending a
  channel within `stop_polls` reads; a decode error raising an error bit.
- DW_axi_dmac: `max_block_items` (4096 assumed, Linux's default when the build is unknown).
- DW_apb_ssi's DMA: TX request while TXFLR is at or below DMATDLR, RX while RXFLR is above
  DMARDLR, single requests at any level (4.10's handshake as RP1's v4.02a has it); DR taking
  8- and 16-bit writes from the engine.

## Not supported
- I²C: 10-bit addresses and high speed (`unsupported` at attach), target mode, SMBus
  features, general call and START bytes, DMA (IC_DMA_CR).
- SPI: LSB first, half duplex (3-wire), words below 4 bits (`unsupported` at attach), dual
  and quad I/O, TI SSP and Microwire frames, target mode, the RX sample delay.
- Stopping an I²C or SPI transfer mid-way on cancel: it finishes.
- I²S: the left-justified, right-justified and DSP formats (`unsupported` at open),
  channels 1 to 3 of the block (TDM over more data lines), WLEN 12 and 20, SCLKG clock
  gating, DMA (the controller's completion probe uses TFCR, which DMA's handshake also
  reads).
- DMA: scatter-gather of one lease (one block a side), memory-to-memory chains of more
  than one block from the queue, suspend and resume, the engine's own flow control
  (peripheral as flow controller), multi-block types other than linked lists, channel
  interrupts other than the end and the errors.

## Verification
Per-test detail is in `tests/README.md`.
- `designware_i2c_test` (23 cases): the I²C contract polled, by interrupt and without
  lines; SCL counts; refusals, a second start, a block that hides its FIFO depth; past the
  FIFOs; NAKs, stretches, the bus clear.
- `designware_ssi_test` (21 cases): the SPI contract on native and GPIO selects, polled and
  by interrupt; probes, divider, a second start; past the FIFO; select timing; word sizes.
- `designware_i2s_test` (21 cases): the I²S contract polled and by interrupt; the build and
  refusals; widths; streams past the FIFO, also polled only at next_due(); gaps reported and
  counted; cancels; stop; the target role; TXFO; a dropped link; the interrupt mask.
- `designware_dma_test` (27 cases): start, the queue's config, claims, copies polled and by interrupt,
  chains, peripheral pacing, refusals, errors, bounds, cancels, the abort fallback, a
  wedged channel, an end with the enable held, stale tickets, a dropped link, the barrier,
  the decoders.
- `designware_ssi_dma_test` (17 cases): the path's config; the SPI contract over DMA on native and GPIO
  selects, polled and by interrupt; a native select past the FIFO, also with a slow TX
  channel; a slow RX channel; handshake levels; chain errors before and after the select,
  a wedged channel, a refused lease, the bound, a dropped link.
- Through RP1's endpoint: `rp1_i2c_test`, `rp1_spi_test`, `rp1_i2s_test` and
  `rp1_dma_test` (`hal/rp1`).
- `designware_fuzz`: hostile status registers and DMA write-back; every transfer and
  stream operation ends within its bound.
- Mutations: `tests/mutations.json` (`tools/mutate.py --spec`).

## Benchmarks
`designware_bench`, polled, over the models: a 32-byte I²C write 4,263 ns, a 64-word SPI
exchange on a GPIO select 5,409 ns. 2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware
threads, not pinned), linux-clang (clang 20, optimized), under the measurement lock on a
quiet machine (1-minute load 0.99 to 1.14, no other work), `tools/bench/collect.py
--runs 5 designware_bench`, fastest median of five.
