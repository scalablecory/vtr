# oscillator

Status: experimental (0.1.0). Decision 0058.

Oscillator support against a PPS reference, independent of the hardware: how stable each
oscillator is now, which one to use for a given averaging time, and a model of its
frequency (offset, aging, temperature). The disciplining loop itself is `gpsdo::discipline`
(decision 0032); decision 0058 records its measured lock time and jitter.

- `statistics.hpp`: `pps_statistics<K, Window>` takes the phase of each pulse as the
  oscillator's counter saw it (oscillator minus reference, integer picoseconds) and keeps
  windowed ADEV, MDEV, TDEV and TIE rms (`stability/windowed.hpp`, exact) at K octave
  averaging factors over the last `Window` samples. A missing pulse (`gap()`) restarts
  the windows instead of bridging the gap. `reports` exports the four as
  `stability::deviation_report`s (adev and mdev in 1e-18, tdev and tie in ps).
  `selector` chooses the oscillator with the least windowed ADEV at one averaging
  factor, among those with at least 30 terms, keeping its choice unless another is
  better by a ratio over 1.2.
- `model.hpp`: `model` learns y = y0 + d t + c1 dT + c2 dT^2 by recursive least squares
  (`estimation::rls`) from the frequency of each interval between pulses, whitened by
  the PPS phase noise; aging and temperature in one regression, so a temperature swing
  is not learned as aging nor aging as a tempco. `no_temperature` for an oscillator
  without a sensor (y0 and d only). `frequency(t, T)` predicts.

Example: `examples/oscillator_example.cpp` (two oscillators against one PPS: their
windowed ADEV at 1 s and 64 s and the one chosen for each).

Untrusted input: none (phase samples from the composition's capture driver).
Footprint gate: `oscillator_footprint`

## Not supported
PPS capture itself (phase 13's `pps` item), flicker-floor detection, a loop other than
`gpsdo::discipline`, MTIE over the window (`stability::mtie` is exact and can run beside
it).

## Ownership, cancellation, allocation
Values only; no allocation. `pps_statistics` owns its history ring (it points into the
object, so it is not copyable).

## Limits and frames
- History: the next power of two above `Window + 3 * 2^(K-1) + 1` samples per
  oscillator, an entry of 3 wide sums each (MDEV and TDEV need the first moment).
- Phase in picoseconds as `int64_t`: an accumulated phase difference of up to 106
  days (2^63 ps); the composition keeps the phase it passes within that (an oscillator
  off by 1e-3 reaches it after 290 years).

## Known hazards
- **A wrong PPS phase noise** in `model_config` over- or under-weights each interval;
  the frequency estimate is unbiased either way, its reported uncertainty is not.
- **Hysteresis delays a needed switch** by up to the time the windows take to show a
  1.2 ratio; a composition that must react to a failing oscillator at once should also
  watch the oscillator's own alarms.
- **Dropouts bound the averaging time** (review P13T-8): a dropout restarts the windows,
  and ADEV at factor 2^i needs 2^(i+1) + 1 consecutive pulses. With one pulse in 200
  missing nothing past 64 s is reported and `selector::choose` returns -1 there.
- **The model never forgets** (`model_config::lambda` = 1, review P13T-11): an
  oscillator whose aging rate changes over months is fitted with one line through its
  history. A forgetting factor is not the default because, measured, it breaks the
  constant-temperature case: with a memory of 30 days the unexcited y0-tempco direction
  winds up to its prior and the 6-day test's drift and prediction fail (drift off by
  more than 5%, prediction by more than 2e-12). A composition that runs for months
  sets `lambda` with a temperature that moves, or restarts the model on a schedule.

## Verification
`tests/oscillator_test.cpp` (`oscillator_test`): the windowed ADEV of two simulated
oscillators of opposite character (quiet at 1 s but wandering; noisy at 1 s but steady)
tells them apart at 1 s and 512 s, and white FM's ADEV is its q within 10%; the
selector picks each for its averaging time, keeps its first choice between two of the
same kind (one switch in 3400) and chooses none without 30 terms; a dropout restarts the
windows (a 10 us jump across it is not seen); the telemetry export (24 metrics for 3
factors); the model separates aging (2e-15/s) from a 3e-10/K tempco over a +-2 K swing,
and at constant temperature learns the aging without a tempco; the PPS loop
(`gpsdo::discipline`) on a simulated OCXO, seeds 22 and 23 (the noisiest of 21 to 28),
locks at 1140 and 1152 s (bound 1500 s), holds 0.58 and 0.69 ns rms from 1 h to 4 h
(bound 1 ns) with an output ADEV(128 s) of 5.7e-12 and 3.4e-12 (bound 8e-12; decision
0058 as amended); with one pulse in 200 missing, ADEV is reported up to 64 s and not at
128 s (the limit decision 0058 states).

## Benchmarks
`benchmarks/oscillator_bench.cpp` (`oscillator_bench`): not yet measured (the machine
was shared with other builds when this landed).

| Benchmark | ns/op |
|---|---|
| statistics push (4 estimators x 10 factors) | not yet measured |
| model pulse | not yet measured |
