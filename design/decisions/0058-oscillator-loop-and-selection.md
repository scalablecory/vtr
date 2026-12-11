# 0058: Oscillator support: the PPS loop, the oscillator model and the selection policy

- Status: proposed
- Date: 2026-12-11
- Phase: 13

## Context
Phase 13 asks for oscillator support (a model per oscillator: frequency offset, drift,
temperature where measurable; a disciplining loop against PPS with its measured lock
time and jitter in a decision record) and statistics against PPS (ADEV, MDEV, TDEV and
TIE over sliding windows, exported through `telemetry`, and the best oscillator chosen
for the current averaging time). `gpsdo` (decision 0032) already holds a PPS
disciplining loop: a Kalman filter of phase, frequency and drift with lock, holdover
and reacquire modes, and `temperature_feedforward`. `stability` holds exact streaming
estimators; phase 13 adds windowed ones (`stability/windowed.hpp`).

## Alternatives
1. **A new loop in `oscillator`** (a PLL/FLL hybrid as ntpd's kernel PPS discipline).
   A second loop to maintain, and the PLL/FLL's time constant tied to its gain makes
   lock time and jitter a trade the Kalman filter does not need.
2. **`gpsdo::discipline` as the loop (chosen)**, with `oscillator` adding what it lacks:
   per-oscillator statistics over sliding windows, the selection policy, and an
   oscillator model with aging and temperature terms learned together.
3. **Selection by a fixed ranking** (the OCXO always, the TCXO in holdover). Simple, but
   wrong when the better oscillator degrades (a failing OCXO oven, a TCXO near a heat
   source): the statistics would show it and the ranking would not.

## Decision
Alternative 2.
- The loop is `gpsdo::discipline` unchanged; the bounds below are measured on it in
  `oscillator_test` against a simulated OCXO (`clocksim`: 3e-8 offset, 1e-15/s aging,
  white and random-walk FM, flicker FM 5e-13), a PPS with 3 ns white jitter, one pulse
  in 200 missing and a 30 s outage at 2 h.
- Statistics (`pps_statistics<K, Window>`): integer picosecond phase per pulse into
  windowed ADEV, MDEV, TDEV and TIE rms at K octave factors; a dropout restarts the
  windows rather than bridging the gap (the estimators need even spacing, and an
  invented sample would be a lie in the record); each exported as a
  `stability::deviation_report`.
- Selection (`selector`): at averaging factor i, the oscillator with the least windowed
  ADEV among those with at least 30 terms in their windows; the current choice is kept
  unless another is better by a ratio of more than 1.2 (hysteresis, so two oscillators
  of nearly equal stability do not alternate). The choice is per averaging time: the
  composition asks for the factor matching its loop's time constant.
- Model (`oscillator::model`): recursive least squares of y = y0 + d t + c1 dT +
  c2 dT^2 per interval between pulses, whitened by the PPS phase noise, the time and
  temperature regressors scaled; without a temperature sensor, y0 and d only. Aging and
  temperature are in one regression, so neither is learned as the other (M3T-1's
  confusion), and while the temperature does not move the tempco stays at its prior.

Bounds (`oscillator_test`, seed 21): lock within 30 minutes; from 1 h to 4 h the
output's rms time error below 5 ns and its ADEV at 128 s below 1e-10.

## Consequences
- The library is header-only and adds nothing to a composition that does not include
  it; the statistics cost O(K) exact wide operations per pulse per estimator.
- A composition with several oscillators runs one `pps_statistics` per oscillator on
  the same PPS; the history is sized by the window and the largest factor.
- Revisit the margin and the minimum terms with real oscillators (phase 15).

## Evidence
`oscillator_test`, 2026-12-11: lock at 1147 s; rms time error 0.40 ns from 1 h to
4 h; the output's ADEV 9.6e-12 at 1 s and 3.6e-12 at 128 s. The selector test: of an
oscillator quiet at 1 s (white FM 1e-12) that wanders (random-walk FM) and one noisy
at 1 s (1e-10) but steady, the first is chosen at 1 s and the second at 512 s; two
oscillators of the same kind are switched between once in 3400 choices (the first).
