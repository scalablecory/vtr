# 0099: Portable ADC concept: one conversion or a paced capture

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-13
- Phase: 13f
- Governs: `libraries/platform/adc/`, `hal/rp1/`, `hal/rp2350/`

## Context
Phase 13f's RP1 item includes the ADC and its temperature sensor. Decision 0088 gave the
buses (GPIO, SPI, I²C, I²S, PWM) portable concepts with contract suites and simulated
implementations; no ADC concept exists. The RP1 datasheet documents only the ADC's base
and interrupt (source 52); its register block is taken to be the RP2040's (RP2040
datasheet 4.9): a 12-bit SAR converter at a 3.3 V reference with five inputs (four
external, one the temperature sensor), one-shot and free-running conversion, a 4-deep
FIFO with an error flag per sample, an overflow flag and a level interrupt, and a
divider that paces free-running samples. The RP1 datasheet (3.3.1.1) warns that polling
the ADC's status registers slows its RIO: a driver should take samples from the FIFO by
interrupt.

What callers do with an ADC: read a voltage now and then (a battery, a potentiometer, a
temperature), or take a block of samples at a fixed rate (a waveform, an average). Both
need the code's meaning (bits, reference) to turn it into a voltage.

## Alternatives
1. **Fold the ADC into an existing concept** (an `io::byte_stream` of samples): a stream
   has no single read, no rate, and no way to say samples were lost.
2. **A synchronous `read()` only**, as `serial-bus`: a conversion is 2 µs, but a capture
   lasts its whole duration and would block the core.
3. **A library of its own**, `adc`, with `read` and `capture` awaiters over
   `io::op_table`, as decision 0088's buses (chosen).

For lost samples:
- **Fail the capture with an overrun error**: the caller loses what came, and must
  resubmit while the signal goes on.
- **Report a discontinuity and go on** (chosen), as decision 0088's I²S streams do: the
  capture completes with every sample it asked for and a flag saying the series has a
  gap.

## Decision
- **1. Library**: `libraries/platform/adc`, portable, header-only, depending on `core`,
  `buffer`, `coro`, `time` and `async-io`, never on `executor` (check-deps rule).
- **2. Shape**: a controller's `attach(n)` binds input `n` (decision 0088 item 1's
  errors: `invalid_argument`, `in_use`); a channel has `read(token)`, completing with a
  code, and `capture(lease, samples, rate_hz, token)`, completing with an
  `adc::completion` (status, bytes appended, `discontinuity`, the lease), plus `bits()`
  and `reference_uv()`.
- **3. Codes**: unsigned, right-aligned, 2 little-endian bytes each in a capture.
  `code_for` (floor(V x 2^bits / reference), clamped) and `to_microvolts` (the middle of
  the code's step) are the reference conversions.
- **4. Order and cancellation**: a controller converts for one request at a time, in
  submission order. A queued operation's cancel completes it canceled at once; a running
  capture's stops at a sample with the samples taken.
- **5. Errors** (values, decision 0096 item 4): `invalid_argument` and `unsupported`
  before anything changes (no samples, no room, rate 0; a rate the converter cannot
  pace), `no_buffer_space` for a full queue, `conversion` when the converter flags a
  conversion (a capture stops there), `timeout` at a bound the controller derives from
  the request, `fault` for a register reading all ones.
- **6. Lost samples**: a capture that could not take samples in time (a FIFO overflow)
  goes on and sets `discontinuity`.
- **7. Contract**: `adc::testing::run_case`, which every controller passes against its
  model or simulation; a cancel of a running capture is each implementation's own test,
  since the suite has no trigger while a capture runs.

## Consequences
- A temperature sensor is an input whose code the driver converts with its part's
  formula; the concept carries no units beyond the voltage.
- Differential inputs, signed codes, gain and DMA captures are not in the concept; a
  converter that has them extends it then.

## Evidence
- RP1 datasheet (2023-11), 3.3.1.1 and Table 2 (the ADC's base and source); RP2040
  datasheet 4.9 (the register layout taken for RP1, unverified on hardware).
