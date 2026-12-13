# sciosense

Status: experimental (0.1.0). Decisions 0025, 0036, 0086.

ScioSense parts on SPI, as the GPSDO HAT uses them: the AS6500 four-channel
time-to-digital converter (two of them, on one SPI bus). A header-only driver over a
`serial-bus` endpoint: configuration, start and FIFO read-out. Turning a result into time
against the reference is `gpsdo`'s capture path (`capture.hpp`), whose `decode_result`
this driver uses for the result bytes; nothing here knows a board.

- The 17 configuration bytes from a config, written and read back before measurement
  starts.
- One channel's result, or a drain of all four on the interrupt, bounded in rounds, with
  channels that may have overrun flagged.

Untrusted input: the converter's configuration read-back and result bytes, fuzzed by `sciosense_as6500_fuzz`
Footprint gate: `sciosense_footprint`

## Where it lives, and why
`hal/sciosense`, a driver component named for the vendor, as `hal/arm` and
`hal/cadence` are: it names a device and its registers (decision 0025: `hal/`, kind
`driver`) but no OS or MCU, taking its bus through the `serial-bus` concepts (decision
0036). The HAT's other parts are in `hal/ti` and `hal/skyworks`. The register model is
`tests/as6500_model.hpp`, as `hal/arm/tests/pl011_model.hpp` is.

## API
`vtr/sciosense/as6500.hpp` (`vtr::sciosense::as6500`):
- `config`: STOP channels, REFCLK and RSTIDX pins, `high_resolution`, the FIFO read modes,
  `divisions` (REFCLK_DIVISIONS), `refid_bits`, and the fixed bytes CFG6 to CFG16.
  `config_image(config)` gives the 17 bytes (or `out_of_range`); `converter_for(config)`
  the matching `gpsdo::converter_config`.
- `tdc<Spi, Delay>`: `start(config)` (spiopc_power, tPOR, write the image, read it back,
  spiopc_init, tPOR; a read-back of all zeros or all ones is `wrong_id`, any other
  difference `verify_failed`, and measurement is not started), `restart()` (spiopc_init:
  configuration and FIFOs kept), `read_channel(n)` (`empty` or `bad_value`), `drain(sink,
  max_rounds)` (24-byte bursts from address 8 until all four channels read empty, at
  most `max_rounds`; default one more than the FIFO depth).
- `drain_report`: results delivered, results refused as out of range, rounds, the
  channels that gave a full FIFO's worth (`full`: stops may have been lost there), and
  `pending` when the bound was reached with results still coming.
- `spi_mode_required` (mode 1), `max_hz` (50 MHz), `t_por_us` (100), `fifo_depth`.

## Files
- `include/vtr/sciosense/as6500.hpp`: opcodes, the configuration image, the driver.
- `tests/as6500_model.hpp`: the AS6500 register model.

## Register model
`model::as6500`: an opcode per chip select; the configuration written and read with
auto-increment; the result registers read from 8 to 31, a channel's FIFO popped when its
last byte (STOP byte #1) is read and 0xFFFFFF twice when it is empty; power-on reset
(configuration to 0, registers 13 and 14 to 5, FIFOs cleared, measuring stopped); init
(measuring, configuration and FIFOs kept); accesses within tPOR counted. Edges come in
through `stop(ch, refid, tstop)`: stored when measuring and the channel's pin and hit are
enabled and its FIFO (16, 8 or 4 deep) has room, refused when full, and the two stops
after a read from a full FIFO refused (tFIFO_RESTART). `interrupt_low()` is the
INTERRUPT pin, with COMMON_FIFO_READ. Faults: configuration writes lost, MISO stuck low,
nothing on the chip select.

## Ownership, cancellation, allocation
Nothing is allocated. The driver holds pointers to its endpoint and delay. `drain` calls
the sink synchronously, channel by channel within a round; a sink may not call back into
the same driver. Every call is synchronous.

## Limits and frames
`drain`: at most `max_rounds` bursts of 25 bytes (default 17, 9 or 5 by resolution). The
waits: tPOR (100 us) after the reset and after init, two per `start`, one per
`restart`. No coroutines.

## Known hazards
- **Overruns are inferred, not reported.** The chip drops stops while a FIFO is full and
  for two stops after it is read, and says nothing. `drain_report::full` flags a channel
  that gave a full FIFO's worth in one drain; a FIFO that filled and drained between two
  drains without being full at a read is not seen. The capture code downstream (gpsdo)
  must treat a missing edge as missing, which its windows do.
- **A failed burst loses results.** The chip pops a channel's FIFO as its last byte goes
  out; a transfer that fails after that has taken results the driver never saw
  (`lost_bursts` counts such drains).
- **An absent converter reads as empty.** With nothing on MISO every result reads
  0xFFFFFF, the empty marker. `start`'s read-back catches a converter that is missing at
  start; one that drops off later looks like one with no edges.

## Not supported
- Channel combining (CHANNEL_COMBINE), the LVDS interface (AS6501), the quartz reference
  (REFCLK_BY_XOSC), the DISABLE pin.

## Datasheet questions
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

## Verification
- `sciosense_test`: the configuration image byte by byte and its refusals; `start`'s
  sequence and its tPOR waits (no access within tPOR); an absent converter, MISO stuck
  low and no device (`wrong_id`, measurement not started); configuration writes lost
  (`verify_failed`, no init); a bus error at each step of `start`; `read_channel`,
  empty and out-of-range results; `drain` order across channels, an empty drain, a full
  FIFO (flagged; the dropped stops and the two restart stops gone), 4x resolution's depth,
  a converter that never empties (bounded, `pending`), out-of-range results counted, a
  bus error mid-drain (the earlier rounds delivered, the burst's results lost);
  decoding agrees with `gpsdo::decode_result`; two converters on one bus.
- `sciosense_as6500_fuzz`: a converter whose every MISO byte (and bus faults) come from
  the input; `start` succeeds only on a matching read-back, `drain` stays within its
  bound, every result delivered is in range for the configuration.
- Mutations (`tools/mutate.py`, each killed by `sciosense_test`): listed in the commit
  message that added them.

## Benchmarks
See `sciosense_bench` (a four-result drain and a single-channel read over a bus that
answers at once). First numbers: not yet taken on a quiet machine (load 20 to 30 on
2026-12-12).
