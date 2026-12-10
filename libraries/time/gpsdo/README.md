# gpsdo

Status: experimental (0.1.0). Decision 0032; hardware profile
`design/hardware/gpsdo.md`.

The algorithms of a GPS-disciplined oscillator, independent of its hardware: what turns
PPS captures into a disciplined oscillator, an honest holdover and a judged GNSS source.
NTP and PTP are not here; they consume the disciplined clock.

- `pps.hpp`: `pps_phase<Bits>` turns raw capture-counter values of the GNSS PPS into
  exact phase samples (local minus GNSS, s), with the receiver's qErr and the calibrated
  cable/receiver delay applied; counts are extended from the elapsed GNSS seconds, so
  gaps of any length are resolved; a misnumbered edge is refused (its residual jumps by
  a second against the last accepted edge, which the oscillator can move by at most
  `max_offset` per second: so not after a gap longer than 1 / `max_offset`, 1e4 s).
  A streak of misnumbered edges stays refused however long it lasts: while each edge
  keeps to the track of the last refused one it continues the relabel, and the first
  edge back on the accepted track ends it (review M3T-4); `refused()` counts them.
- `monitor.hpp`: `source_monitor` judges a source by the Kalman innovations: outliers
  (NIS gate), steps (a run of same-sign outliers, or a CUSUM alarm on innovations shrunk
  by a known bias allowance), excess noise (NIS window mean); a quarantined source is
  watched and offered back once its residuals follow a line again, with the offset and
  rate to re-align.
- `discipline.hpp`: `discipline`, the loop: a 3-state UD Kalman filter (phase, frequency,
  drift), the modes warm-up, acquire, lock, holdover and recovery, state-feedback
  steering with a time constant per mode, slew and range limits, one phase step in
  acquire, slewing (never stepping) in recovery, and a holdover bound
  (`holdover_sigma`). `crossover_time` picks the loop time constant from the GNSS and
  oscillator noise models. `steering_ledger` recovers the free-running phase from the
  steering applied, for holdover backtesting (`stability::holdover`).
- `compensation.hpp`: `temperature_feedforward`, the free-running frequency against
  temperature (a quadratic, learned by RLS in lock from `discipline::free_frequency()`),
  whose predicted change since the mean temperature it learned at is steered out in
  every mode and reported with `discipline::compensated()`, so a temperature swing in
  holdover is cancelled without GNSS. It learns only while the temperature moves (a
  standard deviation over its memory of `min_spread`, 0.5 K): at a constant
  temperature an update would move the coefficients with the oscillator's aging, and
  nothing pulls them back (review M3T-1). The temperature coefficients' covariance is
  capped (1e-9/K, 1e-10/K^2), which bounds each step; it is not a zero-mean prior.
  Known hazard: aging during a swing is still learned as tempco (no aging term; with
  3e-15/s, 1.85e-10/K and a 1.3 us error over a 2-hour, 5 K holdover ramp in
  `gpsdo_test`; carried to phase 13); `efc_calibration`, the EFC gain from two code holds (mid-scale -+ a span, the
  frequency at each the slope fitted to the phase samples) learned into
  `servo::efc_model`.
- `ensemble.hpp`: `ensemble`, a 6-state filter of the OCXO and TCXO against GNSS with a
  monitor per measurement; the pattern of disturbed measurements names the faulty
  member (GNSS, OCXO or TCXO).

The caller owns the actuator: it turns `discipline_output::request` into an EFC code or
NCO addend (`servo`) and reports what was realized with `applied()`.

Example: `examples/disciplined_ocxo.cpp` (a cold start against the simulated hardware:
warm-up, acquire and lock, with the output's true error).

Untrusted input: none (capture counts and measurement values, not bytes; a faulty or
spoofed source is the source monitor's job, tested with glitches, steps and outages)
Footprint gate: `gpsdo_footprint`

## Not supported
EFC calibration while the loop runs (`efc_calibration` holds the code itself, so the
caller runs it with the loop paused, for example after warm-up and before acquiring; the
measurements correct a gain error meanwhile), feed-forward from features other than the
oscillator's temperature (supply voltage), receiver time-jump detection from
receiver messages (only the phase evidence is used), UTC/leap-second handling (in
`timebase`), the multi-oscillator output selection.

## Ownership, cancellation, allocation
Values only; no allocation. A `discipline` is about 3 KiB (the monitor's windows).

## Limits and frames
- `pps_phase`: the oscillator's phase must move less than half a counter wrap between
  accepted edges (8.9 s for 32 bits at 240 MHz); `max_offset` bounds the believable
  frequency offset (default 1e-4).
- `source_monitor`: a 128-sample recovery window; a 300-sample NIS window.
- The loop runs once per PPS (`tau` = 1 s by default); every update is O(1).

## Known hazards
- **Capture quantization does not average when locked.** A locked oscillator barely moves
  against its own capture clock, so the ±half-count error becomes a slowly varying bias
  (a hanging bridge on the capture side): up to 2.1 ns at 240 MHz. Set
  `monitor_config::bias_allowance` to it (and to half the receiver clock period without
  qErr) or the step detector will call it a fault; a TDC or a dithered capture removes
  it in hardware.
- **The noise model must cover what the oscillator does.** Flicker FM and the tail of
  warm-up are not finite-state; the filter's q2 and q3 must be large enough to cover
  them, or the CUSUM sees model error as a step (found in the twin and fixed by the
  configuration; `fit_noise` on measured stabilities supplies the values).
- **The holdover backtest is only as good as the actuator model.** The free-running phase
  subtracts the steering as the EFC model believes it was; a gain error of 20% leaves
  20% of the integrated steering in it.

## Verification
`tests/gpsdo_test.cpp` (`gpsdo_test`), against the simulated twin (`clocksim`, fixed
seeds): PPS captures across a counter wrap, a misnumbered edge refused (also after 1e5 s of
edges, review NM-3), a relabel streak of 12000 edges refused to its end (M3T-4), a
clock 1e-5 off accepted for 1e5 edges (M3T-7), an ensemble reacquire carrying a 2e-10
rate change and re-opening the covariance for a second step 400 s later (M3T-6), a
two-hour gap
resolved; the crossover time; from a cold start (2e-7 warm-up transient, 3e-8 offset,
EFC gain 20% wrong) warm-up, acquisition and lock within an hour and under 5 ns rms
afterwards with a navigation-grade receiver and qErr; under 10 ns rms without qErr;
two hours of holdover within its predicted 3-sigma bound and under 1 us, then recovery
without a phase step and at a bounded frequency back to lock; 1 us outliers every 500 s
rejected without degrading the output; a 300 ns GNSS step quarantined and then accepted
deliberately without a frequency jump; the ensemble naming GNSS, the OCXO or the TCXO as
the faulty member; the steering ledger within the actuator model's error; in a room
swinging +-2 K over six hours (5e-10/K), the temperature feed-forward learned in 14 hours
of lock cutting the two-hour holdover error from 5.35 us to 78 ns (the check: under a
twentieth); with an oscillator that has no tempco, a constant room in lock leaving the
feed-forward inactive and the holdover unchanged (1.43 ns), and a +-1 K room learning
6e-11/K and keeping lock (review NM-1: the feed-forward used to learn 1.8e-5/K from a
constant room and miss by hundreds of microseconds);
EFC calibration recovering the true gain within 1% from a prior 20% low, and learning
nothing when no sample comes.

## Performance
`benchmarks/gpsdo_bench.cpp` (`gpsdo_bench`). 2026-12-09, Intel Core i7-4810MQ (Haswell,
2.8 GHz), Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs, not
pinned, under the machine lock at a load average of 1.0 to 1.2:

| Operation | ns/op |
|---|---|
| discipline update (one PPS second) | 1361.4 |
| ensemble update (two measurements) | 2516.2 |

At one update per second, a few microseconds a second: negligible on any core vtr
targets, including a Cortex-M at a few hundred MHz.
