# clocksim

Status: experimental (0.1.0). Decision 0032.

The simulated twin of the GPSDO's physics (`design/hardware/gpsdo.md`): every
disciplining, holdover and integrity algorithm is tested against it with fixed seeds
before any hardware exists.

- `normal_source`: seeded normal deviates (splitmix64, Marsaglia polar).
- `flicker<K>`: approximately 1/f noise from K first-order relaxation processes, one per
  decade from a lower corner.
- `oscillator`: phase and frequency of a crystal oscillator with white, random-walk and
  random-run FM discretized exactly (the Zucca-Tavella covariance), flicker FM, drift,
  exponential warm-up, quadratic temperature coefficient and a quadratic EFC curve
  driven by a DAC code.
- `gnss_receiver`: PPS edges with receiver noise, cable/receiver delay, diurnal
  ionospheric wander, quantization to the receiver's own clock (the sawtooth, including
  the hanging bridge when its clock advances by a whole number of periods per second),
  the qErr it reports (or none), and outages.
- `capture_count`: a counter clocked by a simulated oscillator.

All parameters are illustrative; the target parts' datasheet values go into the
parameter structs when known.

Example: `examples/free_run.cpp` (an OCXO and a TCXO free-running for an hour, and a
receiver's PPS sawtooth removed by its qErr).

Untrusted input: none (a simulator; its inputs are the test's parameters)
Footprint gate: `clocksim_footprint`

## Not supported
Flicker PM, phase noise above the 1 Hz sample rate, multipath models, receiver time
jumps and leap-second behaviour, PHY and network timestamp paths (NTP and PTP are out
of scope).

## Ownership, cancellation, allocation
Values only; no allocation. Header-only; nothing is linked unless a test uses it.

## Limits and frames
- Flicker covers about K/2 decades from its lower corner (default K = 16 poles, two per
  decade, from 1 s; one per decade rippled enough to read as random walk).
- The receiver keeps at most 8 outage intervals.
- Capture counts use double time: exact to well under one count for runs up to about
  10^7 s at 240 MHz.

## Known hazards
- **The flicker generator is an approximation** (within roughly a factor 1.5 of flat
  between its corners, tested); use it for qualitative effects, not for verifying an
  estimator's flicker response to better than that.

## Verification
`tests/clocksim_test.cpp` (`clocksim_test`): the oscillator's Allan variance (computed
exactly by `stability`) follows the model's formula over 2^17 samples; flicker FM is
flat between 10 and 1000 s; deterministic terms (offset, drift, temperature, EFC)
integrate exactly into phase; the receiver's sawtooth stays within one clock period, its
qErr correction leaves only receiver noise, outages suppress edges, and a receiver clock
at a whole number of periods per second hangs the sawtooth; capture counters floor and
wrap.

## Performance
`benchmarks/clocksim_bench.cpp` (`clocksim_bench`). 2026-12-09, Intel Core i7-4810MQ
(Haswell, 2.8 GHz), Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs,
not pinned, under the machine lock at a load average of 1.0 to 1.2:

| Step | ns |
|---|---|
| oscillator step (WFM, RWFM, RRFM and flicker noise) | 13128.5 |
| receiver PPS | 577.0 |

About 76,000 simulated seconds per wall second for one oscillator with every noise
process: a simulated day takes about 1.1 s, so the twins' week-long runs stay in ctest.
