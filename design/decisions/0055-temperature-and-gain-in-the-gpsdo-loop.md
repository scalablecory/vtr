# 0055: Temperature and EFC gain in the running GPSDO loop

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-11
- Phase: 13
- Governs: `libraries/time/clocksim/`, `libraries/time/gpsdo/`, `libraries/time/servo/`,
  `platforms/rp2350-gpsdo-hat/`

## Context
Three items carried into phase 13 from the reviews of the `gpsdo` loop (decision 0032):

- M3T-1 (`plan/reviews/2026-12-09-m3-time.md`): `temperature_feedforward` regressed the
  free-running frequency on (1, dT, dT^2). An oscillator's aging changes that frequency by
  the same amount every second; during a swing, the part of that trend the forgetting
  memory cannot follow with the constant correlates with the temperature and was learned
  as tempco (1.85e-10/K with 3e-15/s in the twin, 1.28 us off over a 2-hour, 5 K
  holdover ramp).
- NM-17: in a room swinging +-2 K over six hours, an OCXO of 5e-10/K changes its drift by
  up to 8.5e-17/s^2, far beyond the filter's random-run noise. The source monitor read the
  model error as GNSS steps and left lock for holdover about every 2000 s.
- `efc_calibration` measured the EFC gain only with the loop paused (two code holds at
  mid-scale -+ a quarter of the range, tens of ns of phase).

## Alternatives
Aging in the feed-forward:
1. A time feature, (1, t, dT, dT^2). RLS on an absolute time is ill-conditioned after
   days (c0 and the slope correlate as t^2); it needs a moving origin, which means a
   reparameterization of the RLS state (theta and P) in `estimation`.
2. Learn tempco only from swings long enough to separate aging (gate on the swing's
   length). Keeps the leak, only smaller, and throws away short swings.
3. Regress on differences: block means of the frequency, dT and dT^2 over `block` seconds
   (60), each minus the block `lag_blocks` earlier (30 minutes), with a constant. The
   level drops out; aging is the constant (aging times the lag), a separate parameter.
   Costs a ring of 30 block means (720 bytes) and one update per minute; the derivative
   form halves the temperature signal for a six-hour swing (2 sin(pi/12) = 0.52).

Temperature wander in the loop's model:
1. Raise the filter's q3 for good. Covers the swing, but widens the drift estimate in a
   quiet room as well.
2. A fourth state (the tempco), with the temperature change as a known input in the
   transition. Exact, but every user of `discipline` pays for a 4-state filter.
3. Process noise from the measured temperature: with `tempco_bound` (|dy/dT|), each
   interval's random-walk FM grows by (tempco_bound dT/dt)^2, the rate from a smoother,
   clamped. Nothing when the temperature is not given or the bound is 0. A random-run
   term from the temperature's curvature (the drift changes most where the temperature
   turns, where the rate is zero) was tried and dropped: at a bound of 6e-10/K both
   versions left 7 exits a day, and at 1.2e-9/K the rate term alone left none.

Gain in lock:
1. Regress the free-running frequency estimate on the code. The loop steers the code to
   cancel the oscillator's own changes, so the two are confounded.
2. A square-wave dither of +- A codes added to the loop's code. Reported through
   `applied()`, the loop steers it back out the next second (tried: the estimate came out
   0). So a new report, `perturbed()`: the filter predicts it, the steering leaves it
   alone. The phase is regressed on the integral of the whole code (the loop's own plus
   the dither) with an offset and a frequency per period, so steering that moves in
   step with the dither does not bias the estimate (in the twin, with `perturbed()`, the
   loop's steering barely does: the square wave alone gave the same first estimate; a
   synthetic loop fighting 30% of it biases the square-wave regression to 0.7 g).

How the gain reaches the model: a recursive update (`learn`) counts each hourly estimate
as one more sample and barely moves after the first; one jump of 17% at once left the
filter with 1.1e-11 of unlearned frequency (the error of the last dither step no longer
alternates) and threw the twin's loop out of lock. So `efc_model::set_gain` sets the
slope from the estimate over all periods since start, by at most 5% per estimate.
(Amended 2026-12-11, review P13T-10: the periods since start fade by 1 - 1/16 per
estimate, `dither_config::memory`, so a gain that changes after weeks is followed
within days, not as 1/n.)

## Decision
Differenced regression for the feed-forward (3), with its compensation's reference
temperature held from activation; temperature-driven process noise for the loop (3),
opt-in by `discipline_config::tempco_bound` and `update(sample, celsius)`; the dither
(`efc_dither`, 2) for the gain, stepped into the model with `set_gain`.

## Consequences
- The feed-forward reports aging per second as its first coefficient (it used to be the
  level). Its learning is per block, so `use_after` counts in whole blocks.
- The feed-forward learns only in stretches of lock of 40 minutes or more (600 s to
  settle, 30 minutes to fill the ring): without the tempco bound a swinging room keeps
  it from ever becoming active.
- With a tempco bound the loop's bandwidth widens while the temperature moves and
  narrows when it stops. The bound needs a margin of about two over the true tempco.
  It costs holdover in a moving room with no tempco (45 ns against 1.4 ns over two
  hours in the +-1 K room), since the loop then trusts its drift estimate less.
- The dither costs the output a triangle of +- amplitude * half_period / 2 (3 ns by
  default; 2.56 ns rms against 2.13 ns quiet in the twin). The gain's precision per
  unit time depends only on that amplitude and the PPS noise; a bigger triangle is a
  faster estimate.
- Revisit the 4-state filter if a measured tempco is wanted from the loop itself rather
  than from the feed-forward.

## Evidence
`libraries/time/gpsdo/tests/gpsdo_test.cpp` (seed 7), 2026-12-11: see the gpsdo README's
Verification for the measured numbers of each scenario.
