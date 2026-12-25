# adc

Status: experimental (0.1.0). Decisions 0099, 0243.

Names: target `vtr::adc`, include `<vtr/adc/...>`, namespace `vtr::adc`.

Analogue-to-digital converters as drivers see them: a channel converts once on request,
or captures a buffer of samples paced at a rate, and reports samples it lost rather than
hiding the gap. It is the concept the RP1 ADC driver (`hal/rp1`) implements; it is not a
signal-processing library (filters and averages over samples are the caller's).
[USAGE.md](USAGE.md) shows it in use.

- `read(token)`: one conversion, the code.
- `capture(lease, samples, rate_hz, token)`: the next `samples` codes, 2 bytes each, after
  what the lease holds; `discontinuity` when the converter's FIFO dropped some.
- `read_volts(input)` and `measure(input, samples, rate_hz)`: a reading and a series in
  volts, the series whole or `samples_lost`; `most_volts(input)`: the highest reading.
- `code_for` and `to_microvolts`: an ideal converter's code for a voltage, and a code's
  voltage.
- `channel` and `controller` concepts; `check_capture`, the request check every
  controller makes.
- `describe(error)`: an error in words, for the person who runs the program.
- `sim::converter<Inputs, Depth>`: inputs at voltages a test sets, conversions in virtual
  time, a FIFO that overflows when polled late, and faults.
- `testing::run_case`: the contract suite.

Untrusted input: none.
Footprint gate: `adc_footprint`.

## Files
- `include/vtr/adc/adc.hpp`: errors, the conversions, `completion`, the concepts; the
  semantics are at its top.
- `include/vtr/adc/volts.hpp`: `read_volts`, `measure` with its `samples`, `most_volts`.
- `include/vtr/adc/sim.hpp`: the simulated converter.
- `include/vtr/adc/testing/contract.hpp`: the contract suite.

### Converting
Codes are unsigned and right-aligned; an ideal converter's code is floor(V x 2^bits /
reference), clamped to the top code. What a request may be, the order operations run in,
what a cancel does and what each error means are in the comment at the top of
`vtr/adc/adc.hpp`.

## Ownership, cancellation, allocation
Nothing is allocated. A capture owns its lease from submission to its terminal completion
(io::slot_awaiter's rules, decision 0011) and gives it back on every outcome, the
refused ones included. A cancel of a queued operation completes it canceled; of a running
capture, it stops at a sample with the samples taken. A channel is move-only; destroying
it frees the input, and operations in flight still complete. `measure` lends the
converter its `samples`, which must outlive the converter and serve one call at a time;
what it returns is a view into them.

## Limits and frames
Codes up to 16 bits; a capture of up to the lease's tailroom over 2 samples. The
simulated converter queues `Depth` operations (`no_buffer_space` past it) and has no
coroutine frames of its own; each operation costs its awaiter in the caller's frame.

## Known hazards
- **A late poll loses samples.** A converter's FIFO holds a few codes; a capture whose
  poll comes later than that drops the overflow and sets `discontinuity`. Callers that
  need every sample check it, or call `measure`, which fails with `samples_lost`.

## Not supported
- Differential inputs, signed codes, programmable gain, a converter's own averaging or
  oversampling, and DMA captures: later, if a driver needs them.
- Calibration (offset and gain correction): the caller's, from its part's data.

## Verification
- `adc_test`: the conversions against a long double reference for 8 to 16 bits and three
  references; the simulated converter passes the contract suite (attach checks, codes at
  the bottom, middle, top and clamped, a paced capture, malformed requests, two inputs in
  order, a cancel while queued, injected conversion errors and timeouts) as a 12-bit 3.3 V
  converter and a 10-bit 1.8 V one with a one-code FIFO. It also tests: samples lost to a
  late poll; a cancel stopping a running capture, and a queued one's making `poll()` due;
  a full queue; a timeout at its bound; a channel destroyed under its capture.
- `adc_volts_test`: volts against a long double reference for 8, 12 and 16 bits; the
  highest reading; a series in order, and one with a gap; each error, a stop and a limit.
- The mutation specs, killed by the two tests, are in `tests/mutations.json`.
- The examples of the usage guide run as tests.

## Benchmarks
`adc_bench`: the code for a voltage (12 bits at 3.3 V) 1.2 ns, a read through the
simulated converter 113.8 ns, a 64-sample capture through it 2,823 ns. 2026-12-16, Intel
Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), linux-clang (clang 20,
optimized), under the measurement lock on a quiet machine (1-minute load 0.99 to 1.14, no
other work), `tools/bench/collect.py --runs 5 adc_bench`, fastest median of five.
