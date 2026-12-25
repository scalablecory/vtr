# clocksim tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/time/clocksim/tests/mutations.json`).

## clocksim_test

`tests/clocksim_test.cpp`: the oscillator's Allan variance (computed exactly by
`stability`) follows the model's formula over 2^17 samples; flicker FM is flat between 10
and 1000 s; deterministic terms (offset, drift, temperature, EFC) integrate exactly into
phase; the receiver's sawtooth stays within one clock period, its qErr correction leaves
only receiver noise, outages suppress edges, and a receiver clock at a whole number of
periods per second hangs the sawtooth; capture counters floor and wrap. Each kind of
quartz: the Allan deviation at 1 s is its own number to 20%, and over 2000 seeds the first
rate spreads as wide as its box, to 6%. The receiver's lasting error has its size to 5%
and its correlation after its time over 400,000 s; outages come again on time.

## clocksim_bench_test

`tests/clocksim_bench_test.cpp`: `nmea::receiver` reads the bench's sentences for the right
second and place; an outage takes the pulse, the fix and the name; a miscount changes the
name and not the pulse; the leap second is 23:59:60 and no step in TAI; the DAC pulls from
the next second on and refuses a code out of range; `off()` tells 100 us and 3 ns apart
from a timer of 4 ns; the correction takes the receiver's 8 ns steps out to 0.05 ns.

## clocksim_hat_test

`tests/hat_test.cpp`: the converter channel's coding, bytes and delay; the EFC chain's
weights, LSBs (61.9 and 0.62 uV), RC average, tempcos, noise rms and clamp; temperature
lags and TMP117 rounding; the GNSS PPS event through gpsdo's capture path is the edge's
OCXO time to 122 ps at most, and qErr cancels the sawtooth; the TCXO picks unwrap to the
true OCXO-TCXO phase (138 ps at most, none refused); a 3 K ambient step moves the OCXO by
its tempco plus the reference's (7.31e-11 against 7.32e-11); determinism; each fault
reaches the firmware's view.

## clocksim_hat_loop_test

`tests/hat_loop_test.cpp`: gpsdo's capture path, `discipline` and servo's two-DAC
actuator closed on the twin from power-on (seed 31), each result against a threshold from
the model or the budget:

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

## Findings the twin made

- gpsdo's source monitor false-alarmed four to nine times a day at a `cusum_h` of 8, then
  its default; the default is 15 since (decision 0032's amendment), and the loop uses it.
- The two-DAC actuator's ratio fit is biased when fed during the acquisition's pull-in
  with a wrong fine gain (the loop learns it only in warm-up and lock).
- An untrained converter's gain error and INL repeat on the TCXO channel as a pattern
  (the beat advances the fraction by 0.2 a second), doubling its 1 s AVAR until the
  code-density table is trained.

## Mutations

The README listed fourteen mutations as killed without naming the test that killed
each. `mutations.json` gives each the test case that checks the property it breaks; the
loop's three (steering sign, steering removed, DAC roles swapped) mutate the firmware in
`hat_loop_test.cpp`, the others the twin.
