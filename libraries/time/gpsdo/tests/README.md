# gpsdo tests

The evidence behind the Verification summary in `../README.md`. The capture path's
mutations are in `mutations.json` (`tools/mutate.py --spec
libraries/time/gpsdo/tests/mutations.json`), each killed by the `gpsdo_capture_test` case
its filter names. The clock ensemble's and the disciplining loop's are still prose, below.

## gpsdo_coverage_test and gpsdo_clock_test

`tests/gpsdo_coverage_test.cpp` prints its table: how often the truth lay within `good_to`
of a `gpsdo::clock` on `clocksim::bench`, every second of the hours in question, 4 seeds
a row (linux-clang, a receiver with 2 ns of jitter):

| | inside |
|---|---|
| the first hour, oven and TCXO | 100%, 100% |
| hours 1 to 12: oven, a good one, a poor one; TCXO, a poor one | 100% each |
| the same, a quartz six times worse than `ovenized` | 99.1% |
| an error that lasts, oven: 1 ns, 3 ns, 3 ns told | 100%, 98.9%, 99.9% |
| the same, TCXO: 1 ns, 3 ns told, 3 ns | 100%, 98.4%, **94.6%** |
| 1 hour alone, oven and TCXO | 100%, 100% |
| the eighth hour alone, oven, poor oven, poor TCXO | 100% each |
| the same, the quartz worse than its name; told by its data sheet | **0%**, 100% |
| two hours after 8 hours alone, oven and TCXO | 100%, 100% |
| after a jump of 1 us, oven and TCXO; of 20 ns, oven | 100% each |
| a 10 MHz timer; a DAC that pulls 1.33 or 0.5 of its data sheet; no corrections | 100% each |

`tests/gpsdo_clock_test.cpp`: the events and modes of a day with an outage, a jump and a
miscount, in order and nothing besides; no refusal in nine days with 0, 1 and 3 ns that
last; 8 of 8 jumps of 1.1 times `blind_below` noticed and none of a quarter of it; the
forecast of 8 hours within 5% of what came. Mutations of both: `mutations.json`.

## gpsdo_ensemble_clock_test

`tests/gpsdo_ensemble_clock_test.cpp` prints this table: a `clock` that follows receiver 0,
and an `ensemble_clock` of it, a poor (6 ns) and a good receiver on one roof, and a TCXO.
Hours 1 to 12, 3 seeds; how often each time was within its `good_to`, and how far the
ensemble and the clock were off, root mean square (linux-gcc):

| | ensemble | clock | receiver | ensemble off | clock off |
|---|---|---|---|---|---|
| a day | 100% | 100% | 100% | 0.47 ns | 1.36 ns |
| 3 ns that last, in each receiver | 97.9% | 99.4% | 98.6% | 1.88 ns | 2.44 ns |
| 3 ns that last, on the roof | 100% | 100% | 100% | 0.89 ns | 1.36 ns |
| the clock has a TCXO | 100% | 100% | 100% | 0.64 ns | 0.76 ns |
| receiver 0 jumps by 100 ns | 100% | 100% | 100% | 0.47 ns | 72.72 ns |
| receiver 0 drifts by 0.02 ns/s | 98.9% | 99.0% | 98.9% | 0.71 ns | 184.21 ns |
| receiver 0 is gone for 4 hours | 100% | 100% | 100% | 0.44 ns | 84.37 ns |
| all are gone for 4 hours | 100% | 100% | 100% | 59.70 ns | 84.37 ns |
| the same, the clock has a TCXO | 100% | 100% | 100% | 1.81 us | 2.45 us |
| and its DAC pulls 1.33 times what it should | 100% | 100% | 100% | 1.83 us | 2.40 us |

The drift is why a receiver that was found wrong has to agree before it is believed again:
taken back at its new place each time, the row was 70.6%, and the ensemble 4.91 ns off.

On linux-aarch64, in the emulator, the three cases of this table are left out, and
`gpsdo_coverage_test` counts over one seed for each row: the arithmetic is the same.

## gpsdo_two_receivers_test

`tests/gpsdo_two_receivers_test.cpp`: two receivers of 2.1 ns, one of which drifts from the
third hour on, up to 60 ns, or jumps; six days for each row. The numbers below are from 24
days for each row, on half of which the clock's own receiver was the one (linux-gcc, `-O2`).
"Before" is the name that the filter's own test gave.

| quartz | drift, ns/s | before: right, wrong, none; `good_to` held | now: right, wrong, none; `good_to` held | worst error now |
|---|---|---|---|---|
| ovenized | a jump of 100 ns | | 24, 0, 0; 100% | 1.7 ns |
| | 1 | 24, 0, 0; 100% | 13, 0, 11; 100% (over in a minute) | 2.9 ns |
| | 0.1 | 23, 1, 0; 85.1% | 24, 0, 0; 98.7% | 6.0 ns |
| | 0.05 | | 24, 0, 0; 98.7% | 9.2 ns |
| | 0.03 | 14, 10, 0; 56.5% | 0, 0, 24; 100% | 31.1 ns |
| | 0.01 | 7, 17, 0; 39.0% | 0, 0, 24; 100% | 31.1 ns |
| | 0.001 | 2, 3, 19; 31.2% | 0, 0, 24; 100% | 31.9 ns |
| | none | | 0, 0, 24; 100% | 1.7 ns |
| TCXO | a jump of 100 ns | | 24, 0, 0; 100% | 3.5 ns |
| | 1 | 12, 12, 0; 45.1% | 0, 0, 24; 100% | 31.0 ns |
| | 0.1 | 11, 13, 0; 45.9% | 0, 0, 24; 100% | 31.6 ns |
| | 0.01 | 13, 11, 0; 48.5% | 0, 0, 24; 100% | 31.6 ns |
| | none | | 0, 0, 24; 100% | 3.1 ns |

31 ns is half of the 60 by which they were apart at the end: nobody can do better who cannot
tell which one is right.

One mutant survives by intent: without the guard that keeps the filter's own word on two that
part slowly out of `doubt()`, nothing changed in 78 days at 13 rates of drift. The allowance
for such a pair in `weigh()` keeps the filter from giving its word.

## gpsdo_test

`tests/gpsdo_test.cpp`, against the simulated twin (`clocksim`, fixed seeds):

- PPS captures across a counter wrap; a misnumbered edge refused (also after 1e5 s of
  edges); a relabel streak of 12000 edges refused to its end; a clock 1e-5 off accepted
  for 1e5 edges; an ensemble reacquire carrying a 2e-10 rate change and re-opening the
  covariance for a second step 400 s later; a two-hour gap resolved; the crossover time.
- From a cold start (2e-7 warm-up transient, 3e-8 offset, EFC gain 20% wrong) warm-up,
  acquisition and lock within an hour and under 5 ns rms afterwards with a
  navigation-grade receiver and qErr; under 10 ns rms without qErr.
- Two hours of holdover within its predicted 3-sigma bound and under 1 us, then recovery
  without a phase step and at a bounded frequency back to lock; 1 us outliers every 500 s
  rejected without degrading the output; a 300 ns GNSS step quarantined and then accepted
  deliberately without a frequency jump; the ensemble naming GNSS, the OCXO or the TCXO as
  the faulty member; the steering ledger within the actuator model's error.
- In a room swinging +-2 K over six hours (5e-10/K) with a tempco bound of 1.2e-9/K, no
  lock exit and no step fault in 12 hours (and none in a day, 18.5 ns rms), a 300 ns GNSS
  step still quarantined; without the bound, 8 exits in 7 hours and 31 in a day (over a
  day, 6e-10/K left 8 exits, 2.4e-9/K gave 13.1 ns rms and 5e-9/K 9.3 ns); a NaN
  temperature adding nothing and 100 K and 1000 K glitches clamped alike.
- In that room the temperature feed-forward learned in 14 hours of lock cutting the
  two-hour holdover error from 2.12 us to 2.8 ns (the check: under a twentieth), and with
  aging of 3e-15/s as well learning 2.43e-15/s of aging, 4.13e-10/K (0.8 of the truth,
  the EFC model's units) and cutting it to 16 ns.
- With an oscillator that has no tempco but ages 3e-15/s, a 12-hour swing then a day at a
  constant 30 C learning -2.4e-14/K and missing a 2-hour, 5 K holdover ramp by 1.91 ns
  against 4.25 ns plain (before the differenced regression 1.85e-10/K and 1.28 us); a
  constant room leaving the feed-forward inactive and the holdover unchanged (0.03 ns);
  a +-1 K room learning -3.6e-14/K and keeping lock.
- The monitor alone, on made-up innovations: a good source with independent errors called
  faulty at most 5 times in 200 days (2 expected); with half a standard deviation more
  that wanders over 100 samples, more than 50 times in 10 days, and never once
  `bias_allowance` is three times that; a lasting shift of one standard deviation found
  after 20 to 40 samples on average. Their three mutations are in `mutations.json`.
- EFC calibration recovering the true gain within 1% from a prior 20% low, and learning
  nothing when no sample comes; the EFC dither, in lock, moving a gain 17.5% low to 0.9%
  of the truth in five estimates of 32 periods without leaving lock (2.56 ns rms against
  2.13 ns quiet; its first estimate, with the model still 17.5% low, 1.9% high),
  discarding periods with a missing sample (exact on a synthetic phase with an offset and
  a frequency), exact against a synthetic loop that fights 30% of the dither (regressed on
  the whole code), and not starting without a model gain.
- The discipline at any update interval: "the discipline's durations are seconds at any
  update interval" (acquire, lock and holdover at the same seconds for tau 1 and 10), "a
  duration that tau divides is not lengthened by the division's rounding" and "max_slew
  is per second"; their five mutations are in `mutations.json`.

## gpsdo_ensemble_test

`tests/clock_ensemble_test.cpp`, clocksim oscillators with fixed seeds, each result
against its closed form (numbers from an -O2 run):

- Two independent 3 ns references with a white-FM 1e-20 clock: 0.548 ns rms with one
  (scalar Riccati theory 0.543) and 0.467 ns with both (theory 0.455; ratio 0.854 against
  0.838), the filter reporting the theory within 1%.
- In 200 s of holdover after 200 s of lock, three clocks of white FM q, q and 2q at 0.657
  of the best clock alone (filter's own 0.635, theory sqrt(1/2.5) = 0.632; 250 runs,
  about 6% sampling error; 0.664 in a 1000-run probe), the error within its reported
  variance.
- A box's PPS and 10 MHz declared as one clock at 0.701 (filter 0.709, theory 0.707) with
  actual/reported variance 0.89, and undeclared 1.44 (theory 5/3).
- GNSS and a box sharing a 3 ns common error, declared as a group 0.545 ns rms (theory
  0.551) with actual/reported 0.97, undeclared 1.44 (theory, the mismatched-gain filter,
  1.46); a slow common error (Gauss-Markov, 100 s, 2 ns) declared with actual/reported
  0.88 and 1.4 ns rms, undeclared claiming 1/23 of its 1.9 ns error.
- The local oscillator steered by a +-1e-9 square wave told through `applied_local()`,
  under 0.8 ns throughout; a Pi clock (white FM 1e-14) with a mean gain on the ensemble
  time of 2.6e-11 against GNSS's 3.3e-3 and the ensemble the same to 1% with or without
  it.
- A TCXO gap of 10 s resumed and one of 1000 s ending 1 us away restarted, used every
  epoch after its return and within 32 ps of its new phase, GNSS back after 600 s, no
  fault, under 0.5 ns throughout.
- A 200 ns step in GNSS, an external reference, the TCXO, a box (PPS and 10 MHz) and the
  local oscillator attributed in the step's epoch to that member, that source and the
  local oscillator; a GNSS step with an external reference moving GNSS's offset by 200 ns
  and time by 53 ps, alone moving time by the step, the TCXO never quarantined; a derived
  read-back fault attributed to it and the estimate bit-identical with and without it;
  invalid declarations refused.
- The characterizer recovering q1 of three oscillators (1e-20, 2e-20, 4e-20) within 3%,
  GNSS's r within 2%, the TCXO's random-walk FM within a factor 1.4 and a Pi clock's level
  within 1% from 2^15 epochs of pair records, the Pi's weight at 1 s 6e-5, `configure()`
  writing the fits; gaps skipped exactly (998 + 946 terms) and the local steering removed
  (pair AVAR equal to 1e-3).

## gpsdo_capture_test

`tests/capture_test.cpp`, against a simulated AS6500 channel (REFID, a floored and
clamped code of (1 + gain) f + INL(f), Gaussian timing noise; fixed seeds):

- Exact cases: a quarter period to 2^30 exactly, one LSB rounded to the nearest 2^-32,
  `ref_time` borrow and carry.
- REFID extended 1e13 periods (596046 wraps) from the coarse count, edges one wrap apart
  told apart, a sequence across the 24-bit wrap.
- An edge 1 ps before and 1 ps after a reference edge, the window centred in the wrong
  period, resolved on both sides, at period 1000 and at the wrap itself; the same edges
  with the window wholly on the wrong side refused.
- The window's inclusive ends exact to the tick, bad windows, a wrong period, the empty
  marker, a stop at `REFCLK_DIVISIONS`, a REFID too wide.
- The code-density table on 2^24 uncorrelated edges of a converter with a gain error of
  -2e-3, a 40 ps one-cycle INL, a 10 ps 64-cycle INL and 20 ps rms noise: worst error
  214.5 ps raw, 17.9 ps calibrated (6.5 ps rms; bound 39.8 ps); gain -1.915e-3.
- Halving and its carry, codes out of range skipped, the identity before `min_count`.
- `pps_phase`'s TDC path equal to the counter path on whole counts (a two-hour gap, a
  misnumbered edge), a fraction reaching the phase exactly, a misnumbered edge refused.
- End to end, GNSS PPS edges swept through 20 periods by a 1e-9 offset, through that
  converter, its coarse windows and `pps_phase`: 20.4 ps rms about a line with the table,
  84.1 ps without.
- The frequency unwrap exact on a 5/6 period (12 MHz on 10 MHz), an out-of-bound sample
  refused with the state kept, an ambiguous one and a run of misses starting new
  segments, an older capture refused.
- A 12 MHz input 2e-7 off, picked 300 times a second for 10 s with a 1 s outage: every
  edge count right, one new segment at the outage, 19.65 ps rms against the truth with
  20 ps in.
- A common edge on two converters with 20 ps each: skew 1229.88 ps against 1230, spread
  28.63 ps against sqrt(2) x 20 = 28.28.

## gpsdo_capture_fuzz

`fuzz/capture_fuzz.cpp` (seed corpus in `fuzz/corpus/`): a result register and a
configuration and window from the input; an accepted time must carry REFID's low bits
and lie in its window, and a table's fractions must be monotonic.

## Mutations not in mutations.json

These were run and killed (the clock ensemble's with `-p linux-clang`), but the prose
does not say which line each changed, and they are not yet rewritten as specs with exact
`from` and `to` text; doing so needs a reading of `clock_ensemble.hpp`,
`characterize.hpp`, `compensation.hpp` and `discipline.hpp`.

Clock ensemble (17), killed by the `gpsdo_ensemble_test` case in quotes: only the first
reference updating ("two independent references"); every member given the local clock's
noise ("three clocks beat", and "very noisy member", which also requires the Pi used
every epoch, not quarantined); a same-clock output measured against a clock of its own
("one box"); the group state left out of the row ("correlated through GNSS"); its
Gauss-Markov correlation set to white ("slow common error"); no restart after a long
absence ("drop out and return"); a reference step always moving time ("moves its offset,
not time"); no local or shared-source attribution, no rewatch, and a re-aligned offset
reopened by its own noise only ("attributed to the member"); `applied_local()` not
shifting the frequency ("known steering"); the characterizer's pair terms across a gap
and its steering removal ("skips gaps"). Two of the seventeen belong to other components'
specs: the N-cornered hat's closed form (`confidence_test`, stability) and `fit_noise`
fitting unresolved points (`estimation_test`).

Disciplining loop, killed by the `gpsdo_test` case in quotes: the tempco bound's rate
term dropped, the rate clamp dropped and a NaN temperature fed in ("keeps lock and still
catches a step", "clamps a glitch"); the feed-forward's aging term dropped ("separates
aging", and "constant temperature after a swing"), its reference back to the running mean
("cuts the holdover error"), its per-block excitation gate dropped; the dither's discard
of incomplete periods, its projection of the line, its regression on the whole code (to
the square wave alone), its 5% step limit, the steering's exclusion of the perturbation
and its relabel ("learns the gain while the loop stays locked", "discards periods").
`efc_model::set_gain`'s curvature term and NaN guard are killed by `servo_test` and
belong in servo's spec.
