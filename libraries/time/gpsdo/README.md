# gpsdo

Status: experimental (0.1.0). Decision 0032; hardware profile
`design/hardware/gpsdo.md`.

The algorithms of a GPS-disciplined oscillator, independent of its hardware: what turns
PPS captures into a disciplined oscillator, an honest holdover and a judged GNSS source.
NTP and PTP are not here; they consume the disciplined clock.

- `pps.hpp`: `pps_phase<Bits>` turns raw capture-counter values of the GNSS PPS into
  exact phase samples (local minus GNSS, s), with the receiver's qErr and the calibrated
  cable/receiver delay applied; counts are extended from the elapsed GNSS seconds, so
  gaps of any length are resolved; a misnumbered edge is refused.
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
Temperature feed-forward inside the loop (available as `servo::learned_feedforward`, not
yet wired), online EFC gain learning inside the loop (it needs deliberate code steps;
the measurements correct a gain error meanwhile), receiver time-jump detection from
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
seeds): PPS captures across a counter wrap, a misnumbered edge refused, a two-hour gap
resolved; the crossover time; from a cold start (2e-7 warm-up transient, 3e-8 offset,
EFC gain 20% wrong) warm-up, acquisition and lock within an hour and under 5 ns rms
afterwards with a navigation-grade receiver and qErr; under 10 ns rms without qErr;
two hours of holdover within its predicted 3-sigma bound and under 1 us, then recovery
without a phase step and at a bounded frequency back to lock; 1 us outliers every 500 s
rejected without degrading the output; a 300 ns GNSS step quarantined and then accepted
deliberately without a frequency jump; the ensemble naming GNSS, the OCXO or the TCXO as
the faulty member; the steering ledger within the actuator model's error.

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
