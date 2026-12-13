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

The GPSDO HAT's twin, `hat.hpp` (`design/hardware/gpsdo-hat.md`; ad-hoc plan item L8):
- `as6500_channel`: one AS6500 stop channel (delay, timing noise, gain error, a one-cycle
  and a 64-cycle INL; REFID and TSTOP as CHANNELn's six SPI bytes). The capture tests in
  `gpsdo` use it too.
- `efc_chain`: two DAC8830 codes on one REF7040 (initial error, tempco, aging, noise),
  summed through 1 k / 100 k with the resistors' tempcos, the 47 k / 440 nF low-pass
  (exact first-order average and end value), the output buffer's offset and noise, the
  OCXO's 4 V input limit.
- `board_thermal` and `tmp117_read`: an ambient (level, sinusoidal swing, steps) and three
  board nodes (OCXO flank, TCXO, reference and DACs), each a first-order lag toward the
  ambient plus its self-heating; TMP117 registers (offset, noise, 7.8125 m°C LSB).
- `gpsdo_hat`: the OCXO (EFC from the chain, tempco at its node), the 12 MHz TCXO, the
  receiver (sawtooth on the 65.472 MHz grid, qErr, outages, time jumps), its CLK_OUT,
  the converters with the PIO's coarse windows, and faults (stuck or empty converter, an
  OCXO frequency step). `write_dacs()` then `step()`: one second, whose record carries the
  converter bytes of each input, the PPS's qErr, the three sensor registers and the
  truth. Item F4's composition twin drives it the same way.

All parameters are illustrative; the target parts' datasheet values go into the
parameter structs when known. `hat_defaults()` holds the HAT's, with their sources:

| Part | Values | Source |
|---|---|---|
| OCXO (OSC5A2B02) | ADEV(1 s) 3e-11, flicker 5e-12, aging 5e-10/day, warm-up 2e-7 over 300 s, 2e-11/K, EFC 1 ppm/V | profile's spec (<= 5e-11 at 1 s), r5 (1 ppm/V); the rest illustrative (bench) |
| TCXO (SiT5356) | 120 ppb off, ADEV 3e-11 at 1 s and 1.5e-11 at 10 s, 0.9 ppb/K | r3 (SiTime datasheet) |
| Receiver (LC99T) | 65.472 MHz PPS grid advancing 0.16 tick/s, 13.6 ns rms after qErr, qErr to 0.5 ns, 50 ns delay | r1 (PPS_ClockFreq example), the profile's budget; qErr accuracy bench |
| AS6500 | 20 ps rms, INL 15 + 5 ps, gain -5e-4, delays 2 to 4 ns | DS000640 (noise, INL); gain and delays illustrative |
| EFC chain | REF7040 4.096 V, 2 ppm/K, 37 ppm/1000 h, 0.23 ppm p-p; 1 k / 100 k (0.1 %, 25 ppm/K); 47 k / 440 nF; 7 uV offset; 0.57 uV p-p | notes_ocxo.md, r5 |
| Board | OCXO flank +12 K (900 s), TCXO +6 K (300 s), reference +4 K (300 s); TMP117 offsets within 0.1 K, 4 mK noise | illustrative; TMP117 datasheet accuracy |

Example: `examples/free_run.cpp` (an OCXO and a TCXO free-running for an hour, and a
receiver's PPS sawtooth removed by its qErr).

Untrusted input: none (a simulator; its inputs are the test's parameters)
Footprint gate: `clocksim_footprint`

## Not supported
Flicker PM, phase noise above the 1 Hz sample rate, multipath models, leap-second
behaviour, PHY and network timestamp paths (NTP and PTP are out of scope).

In the HAT's twin: the ensemble outputs (Si5340, their read-backs) and the Pi's inputs
(items L6 and F3); the XIN mux (the PIO counts in the OCXO's domain from power-on, where
the board runs on the TCXO until the OCXO is warm); the OCXO's supply sensitivity
(8e-12/mV); CLK_OUT's behaviour in an outage (it keeps its model); which pulse the qErr
belongs to and its sign (the model takes the edge's own, the bench settles it); the
converter's FIFO depth and SPI timing (L7's register models).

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

`tests/hat_test.cpp` (`clocksim_hat_test`): the converter channel's coding, bytes and
delay; the EFC chain's weights, LSBs (61.9 and 0.62 uV), RC average, tempcos, noise rms
and clamp; temperature lags and TMP117 rounding; the GNSS PPS event through gpsdo's
capture path is the edge's OCXO time to 122 ps at most, and qErr cancels the sawtooth;
the TCXO picks unwrap to the true OCXO-TCXO phase (138 ps at most, none refused); a 3 K
ambient step moves the OCXO by its tempco plus the reference's (7.31e-11 against
7.32e-11); determinism; each fault reaches the firmware's view.

`tests/hat_loop_test.cpp` (`clocksim_hat_loop_test`): gpsdo's capture path,
`discipline` and servo's two-DAC actuator closed on the twin from power-on (seed 31),
each result against a threshold from the model or the budget:

| Scenario | Result | Threshold and its source |
|---|---|---|
| Lock time | 3310 s | predicted 3167 s from the warm-up decay, tc and dwell; < prediction + 300 s |
| Coarse-to-fine ratio | 100.08 +/- 0.15 | the true 99.94 within 3 sigma (calibration step in warm-up) |
| Phase rms, 4 h locked | 1.33 ns | < 2 x 2.95 ns (white PM over tc plus OCXO TVAR at tc); < 13.6 ns budget |
| Phase mean | -0.25 ns | < 3.3 ns (3 sigma of the mean, N / 2tc samples); without qErr about 7.6 ns |
| ADEV 1, 10, 100 s | 2.97e-11, 9.8e-12, 4.0e-12 | free OCXO model 3.04e-11, 1.07e-11, 5.8e-12 (x 1.5; / 2 at 100 s) |
| ADEV 1000 s | 2.3e-12 | < 1.4 x the free OCXO and GNSS combined (2.4e-11) |
| 2 h GNSS outage | 20 ns drift | < 380 ns (3 sigma of the filter's holdover prediction); relocks, no step |
| 300 ns receiver jump | follows it to 4 ns, peak 1.5e-9 | quarantined, no phase step, < 2 jump / tc_recovery |
| 3 K ambient step | 14.6 ns | stays locked; < dy tc + 4 sigma = 78 ns |
| Converter stuck 600 s | 600 PPS refused, 0.7 ns | holdover, < 3 sigma holdover + 4 sigma; relocks |
| OCXO step 1e-10 | 26 ns | < dy tc + 4 sigma = 107 ns; relocks |
| Ensemble (GNSS + TCXO) | 100% of seconds in 3 sigma | >= 99%; characterizer's GNSS r 1.88e-16 (1.85e-16), pair AVAR 2.97e-21 (3.17e-21) |

Mutations (tools/mutate.py): the servo's sign or its output removed, the DAC roles
swapped, qErr dropped, the summing weights swapped, no RC, no EFC to the OCXO, no
temperature to the OCXO, sensor truncation, a stuck converter that still converts, a
picker that does not wait, the receiver jump lost, qErr's sign, the OCXO step lost: 14
of 14 killed.

Findings the twin made: gpsdo's source monitor at its default `cusum_h = 8`
false-alarms about nine times a day at 1 Hz (Siegmund's ARL; four to nine holdovers a
day were seen), so the loop runs with 15; the two-DAC actuator's ratio fit is biased
when fed during the acquisition's pull-in with a wrong fine gain (the loop learns it
only in warm-up and lock); and an untrained converter's gain error and INL repeat on the
TCXO channel as a pattern (the beat advances the fraction by 0.2 a second), doubling its
1 s AVAR until the code-density table is trained.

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

The HAT's second (`gpsdo_hat::step`, 100 TCXO and 10 CLK_OUT picks, both converters):
102,256 ns on 2026-12-12, same machine and build, **at a load average of 21 to 27**
without the machine lock (the oscillator step measured 39,959 ns in the same run, three
times its quiet figure), so about 35 us is expected on a quiet machine. To be measured
again quiet.
