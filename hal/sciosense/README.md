# sciosense

Status: experimental (0.1.0). Decisions 0025, 0036, 0086.

Names: target `vtr::sciosense`, include `<vtr/sciosense/...>`, namespace `vtr::sciosense`.

ScioSense parts on SPI, as the GPSDO HAT uses them: the AS6500 four-channel
time-to-digital converter (two of them, on one SPI bus). A header-only driver over a
`serial-bus` endpoint: configuration, start and FIFO read-out. It is not a time scale:
turning a result into time against the reference is `gpsdo`'s capture path
(`capture.hpp`), whose `decode_result` this driver uses for the result bytes, and nothing
here knows a board. [USAGE.md](USAGE.md) shows it in use.

- The 17 configuration bytes from a config, written and read back before measurement
  starts.
- One channel's result, or a drain of all four on the interrupt, bounded in rounds, with
  channels that may have overrun flagged.

API: `vtr/sciosense/as6500.hpp` (`vtr::sciosense::as6500`): `config` and `config_image`,
`converter_for`, the driver `tdc` (`start`, `restart`, `check`, `read_channel`, `drain`)
and its `drain_report`, and the bus constants (`spi_mode_required`, `max_hz`, `t_por_us`,
`fifo_depth`); the header's comments are the contract. `start` runs spiopc_power, tPOR,
the image written and read back, spiopc_init and tPOR; a read-back of all zeros or all
ones is `wrong_id`, any other difference `verify_failed`, and measurement is then not
started.

Examples: `examples/sciosense_range.cpp` (a laser rangefinder: two edges, picoseconds
apart), `examples/sciosense_pps.cpp` (an oscillator against a pulse per second),
`examples/sciosense_faults.cpp` (what a missing, half connected or flooded converter looks
like), `examples/sciosense_board.cpp` (the rangefinder on an RP2350's SPI block; compiled
for the chip, never run on one).

Untrusted input: the converter's configuration read-back and result bytes, fuzzed by `sciosense_as6500_fuzz`.
Footprint gate: `sciosense_footprint`.

## Files
- `include/vtr/sciosense/as6500.hpp`: opcodes, the configuration image, the driver.
- `include/vtr/sciosense/testing/as6500_model.hpp`: the AS6500 register model, for the
  tests of programs that use the part.

### Where it lives, and why
`hal/sciosense`, a driver component named for the vendor, as `hal/arm` and
`hal/cadence` are: it names a device and its registers (decision 0025: `hal/`, kind
`driver`) but no OS or MCU, taking its bus through the `serial-bus` concepts (decision
0036). The HAT's other parts are in `hal/ti` and `hal/skyworks`.

### Register model
`testing::as6500_model`: an opcode per chip select; the configuration written and read
with auto-increment; the result registers read from 8 to 31, a channel's FIFO popped when
its last byte (STOP byte #1) is read and 0xFFFFFF twice when it is empty; power-on reset
(configuration to 0, registers 13 and 14 to 5, FIFOs cleared, measuring stopped); init
(measuring, configuration and FIFOs kept); accesses within tPOR counted. Edges come in
through `stop(ch, refid, tstop)`: stored when measuring and the channel's pin and hit are
enabled and its FIFO (16, 8 or 4 deep) has room, refused when full, and the two stops
after a read from a full FIFO refused (tFIFO_RESTART). `interrupt_low()` is the INTERRUPT
pin, with COMMON_FIFO_READ. Faults: configuration writes lost, MISO stuck low, nothing on
the chip select. It does not model the reference clock, the RSTIDX pin or noise: the
caller gives each edge its index and time.

## Ownership, cancellation, allocation
Nothing is allocated. The driver holds pointers to its endpoint and delay, which must
outlive it. `drain` calls the sink synchronously, channel by channel within a round; a
sink may not call back into the same driver, and `drain` is `noexcept`, so a sink that
throws ends the program. Every call is synchronous, and nothing is left in flight to
cancel.

## Limits and frames
`drain`: at most `max_rounds` bursts of 25 bytes (default 17, 9 or 5 by resolution). The
waits: tPOR (100 us) after the reset and after init, two per `start`, one per
`restart`. No coroutines.

## Known hazards
- **Overruns are inferred, not reported.** The chip drops stops while a FIFO is full and
  for two stops after it is read, and says nothing. `drain_report::full` flags a channel
  that gave a full FIFO's worth in one drain; a FIFO that filled and drained between two
  drains without being full at a read is not seen. The two stops lost after a full drain
  are not flagged in the next one. The capture code downstream (gpsdo) must treat a
  missing edge as missing, which its windows do.
- **A failed burst loses results.** The chip pops a channel's FIFO as its last byte goes
  out; a transfer that fails after that has taken results the driver never saw
  (`lost_bursts` counts such drains). Results of the rounds before it went to the sink.
- **An absent converter reads as empty.** With nothing on MISO, and MISO pulled up, every
  result reads 0xFFFFFF, the empty marker, so `drain` succeeds with no edges. So it does
  with a converter that lost its power for a moment: it comes back with no configuration
  and does not measure. `check` tells both from a quiet input; call it when edges that
  are expected do not come.
- **Four edges at index 0 and time 0 are taken for a short circuit.** 24 zero bytes are
  what a MISO that is held low reads, and also four valid results at the same picosecond
  of index 0. `drain` gives `wrong_id` for both. `read_channel` sees six bytes and cannot
  tell: with MISO low it gives an edge at index 0 and time 0 each time.
- **An unused RSTIDX pin counts.** `config::rstidx_pin` is on by default. An input that
  nothing drives can restart the index at any time: tie it low, or turn it off.
- **The FIFO's rounds do not pair channels.** The nth result of one channel and the nth of
  another belong together only if neither missed an edge; compare their indexes.

### Datasheet questions
DS000640 v4-00 disagrees with itself in places; these are open until the bench (phase
15) or ScioSense answers:
- **CFG7.** The register overview (Figure 20) gives REFCLK_BY_XOSC plus the fixed value
  "10100011b"; section 7.2.6 gives bits 0 to 6 as "(100011b)" (six digits for seven
  bits); the example of section 9.5 writes 0xD3 (REFCLK_BY_XOSC set, low bits 0x53). The
  driver writes 0x53 (the example's fixed bits, XOSC off), which the AS6501's datasheet
  matches (01, 01, 0011).
- **CFG13.** Figure 20 gives 00000101b (0x05, and section 7.1 says registers 13 and 14
  default to 5); the example and the AS6501 write 0xCC. The driver writes 0xCC.
- **CFG2[5:0].** Figure 20 and 7.2.3 give 000000b; the example writes 0xDF (low bits
  0x1F, the AS6501's REF_INDEX_BITWIDTH and STOP_DATA_BITWIDTH, which section 8.5.4 calls
  "not relevant for reading via SPI"). The driver writes 0.
- **REFID width.** Three bytes are read; section 8.6.3 lists index widths up to 16 bits
  for SPI and `gpsdo` notes 20 bits as a maximum. `config::refid_bits` (24 by default)
  sets what is accepted; the bench settles it.
- **When the FIFO pops.** The datasheet does not say whether reading a channel's last
  byte, or releasing SSN, takes the result. The model pops at the last byte; a burst of
  24 bytes from address 8 reads each channel once either way.
- **tPOR after spiopc_power.** Section 8.5.3 says the reset holds for tHD,SSN (20 ns)
  after the opcode; Figure 9's tPOR (100 us) is "between power-on or initialization
  reset and next communication". The driver waits tPOR after both.
- **spiopc_read_config's range** reads "X=0..17" though there are 17 registers (0 to
  16); the driver reads 0 to 16.

## Not supported
- Channel combining (CHANNEL_COMBINE), the LVDS interface (AS6501), the quartz reference
  (REFCLK_BY_XOSC), the DISABLE pin.
- An interval between two edges as a number: the program subtracts two results.

## Verification
- `sciosense_test` (24 cases): the configuration image and its refusals, `start`'s
  sequence and waits and what each way of failing returns, `check`, `read_channel`, and
  `drain`: its order, bound, flags and errors, a held MISO among them. Case by case:
  [tests/README.md](tests/README.md).
- `sciosense_as6500_fuzz`: a converter whose every MISO byte (and bus faults) come from
  the input; `start` succeeds only on a matching read-back, `check` ends what it began
  only with `restarted`, `drain` stays within its bound, every result delivered is in
  range for the configuration.
- The mutation specs, each killed by `sciosense_test`, are in `tests/mutations.json`.

## Benchmarks
`sciosense_bench` (over a bus that answers at once): a four-result drain 68.1 ns, a
single-channel read 0.4 ns (below what the harness resolves: the compiler folds it).
2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), linux-clang
(clang 20, optimized), under the measurement lock on a quiet machine (1-minute load 0.99
to 1.14, no other work), `tools/bench/collect.py --runs 5 sciosense_bench`, fastest
median of five.
