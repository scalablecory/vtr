# servo

Status: experimental (0.1.0). Decision 0032.

Names: target `vtr::servo`, include `<vtr/servo/...>`, namespace `vtr::servo`.

Control for clock disciplining, independent of what is being steered.

- `pi.hpp`: `pi_controller` (anti-windup by back-calculation, output and slew limits,
  bumpless gain changes and hand-over), `pi_gains::from_time_constant` (type-2 loop:
  kp = 2 zeta / T, ki = 1 / T^2), `rate_limiter`.
- `actuator.hpp`: `sigma_delta<1|2>` (an exact integer noise-shaping quantizer: running
  averages of the codes equal the fixed-point request; saturation carries no error);
  `efc_model` (fractional frequency against DAC code, quadratic, learned online by RLS,
  inverted with Newton steps; the tuning gain is estimated, never assumed: from
  frequencies at codes with `learn`, or set from a gain measured at a code with
  `set_gain`);
  `nco_actuator` (a PTP hardware clock's addend for a fractional frequency, dithered to
  resolve far below one addend step); `learned_feedforward<N>` (a linear correction from
  N features, for temperature and similar compensation).
- `two_dac.hpp`: `two_dac_actuator<Order>` (a correction to a coarse and a fine DAC code
  summed at one EFC pin: the dithered fine DAC steers, the coarse DAC recentres it in
  steps whose frequency excursion is bounded, with the fine path compensating through the
  coarse path's filter exponential; the coarse-to-fine ratio is learned from the
  frequency measured around each step, with its uncertainty; saturation reported, codes
  never wrap; `range()` for the servo's limits).

The estimator (Kalman filter) decides what correction is wanted; these turn it into
codes and keep the integrator honest when the actuator saturates. The GPSDO composes
them (`gpsdo` library).

[USAGE.md](USAGE.md) shows it in use. Examples: `examples/steer.cpp` (a PI loop removing a
phase error), `servo_limit.cpp` (the same loop with and without a known limit, drawn),
`servo_between.cpp` (dithering), `servo_knob.cpp` (a learned tuning curve) and
`servo_trouble.cpp` (the loop's failures, and a test over a hundred clocks).

Untrusted input: none (control values, not bytes).
Footprint gate: `servo_footprint`.

## Ownership, cancellation, allocation
Values only; no allocation.

## Limits and frames
- `sigma_delta`: requests with up to 30 fraction bits and codes within int64 after
  scaling (2^33 codes at 30 bits).
- `efc_model`: frequencies are learned in units of the nominal pull given at
  construction; the RLS covariance is capped (no windup without excitation).
- `two_dac_actuator`: fine codes within 2^(61 - frac_bits) in magnitude, frac_bits <= 30;
  `valid()` lists every requirement (refused configurations hold the start codes and
  report `invalid_config`). The ratio must fit inside the band that triggers no
  recentring (one step must be possible). A step needs `window` seconds of measurements
  before and after it, so steps are at least that far apart; the margin must cover the
  drift of the request over the windows. A ratio fit needs eight measurements.

## Known hazards
- **A wrong EFC sign** (the oscillator rises with code where the model was told it falls)
  makes any loop unstable; the model learns the sign from data, but the loop must not
  start steering until the model has seen frequency at two codes.
- **A tuning model fed at one setting forgets the slope.** `efc_model::learn` forgets
  over some ten thousand updates. In nine simulated runs at nearly one code, with 0.01 ppm
  of noise and an update a second, the slope was off by up to 11% after a day, and after
  three days it had the wrong sign in three of them. Learn while the
  codes vary, or refresh the slope with `set_gain`.
- **Second-order dither is wrong near the ends of the range**: `sigma_delta<2>` needs
  codes a few steps beyond the request, and one that is clamped loses its error (0.25 on
  average for a request of 0.1). Order 1 is right up to the ends.
- **Sigma-delta dither adds high-frequency phase noise** of about one code; choose the
  update rate and the DAC filter so it lies above the loop bandwidth.
- **Non-finite input is held, not reported.** `pi_controller::update` returns its last
  output for a NaN or infinite error or interval, and `nco_actuator::addend` its last
  addend; out-of-range requests saturate at the addend range. The caller sees no error,
  so count NaN at its source. `two_dac_actuator` counts what it refuses
  (`rejected_requests`, `rejected_observations`, `rejected_fits`).
- **The two-DAC excursion bound assumes the model's form.** It covers the ratio's
  estimated uncertainty (k_sigma sigmas), the configured time-constant and fine-gain
  errors and the first interval's slope, not a second pole in the coarse path, a DAC
  glitch on the code change, or a ratio estimate corrupted by an unflagged phase step in
  a measurement window (withhold `observe` for flagged measurements). The ratio's
  variance comes from the regression's residuals, treated as white: with white PM
  measurement noise (differenced into frequency) it is overstated, which is safe.

## Not supported
PID derivative action (phase measurements are too noisy for it), LQR/LQG gain design, gain
scheduling policy (the caller switches gains bumplessly with `set_gains`), sigma-delta
orders above 2. In `two_dac_actuator`: learning the coarse filter's time constant (it is
configured, with a tolerated relative error), a ratio that drifts (with temperature or
age: the estimate's variance only shrinks), changing the fine gain while running (set it
from the EFC model at construction), and outlier rejection of the ratio estimates.

## Verification
- `servo_test` (`tests/servo_test.cpp`): the PI loop settles in its time constant,
  recovers from saturation at once and changes gains without a bump; sigma-delta averages
  stay within two codes of the request at every step; the EFC model learns a quadratic
  tuning curve from noisy data and inverts it within 3e-12; the NCO's average and the
  feed-forward's coefficient.
- `two_dac_test` (`tests/servo_two_dac_test.cpp`), with the HAT's numbers against a pin
  model: recentring steps leave the phase and frequency alone when the ratio is exact,
  stay within the excursion bound when it is 1% wrong, and teach the ratio; the coarse
  filter's transient, saturation, dither, and a closed loop with a `clocksim` OCXO.
- Measured errors, and the mutations tried: `tests/README.md`.

## Benchmarks
`benchmarks/servo_bench.cpp` (`servo_bench`). 2026-12-16, Intel Core i7-4810MQ (Haswell,
2.8 GHz, 8 hardware threads), Clang 20 optimized (linux-clang), not pinned, under the
measurement lock on a quiet machine (1-minute load 0.99 to 1.14, no other work),
`tools/bench/collect.py --runs 5 servo_bench`, fastest median of five:

| Operation | ns/op |
|---|---|
| PI update | 36.6 |
| second-order sigma-delta code | 3.2 |
| EFC model learn + inverse | 281.6 |
| two-DAC update + observe (through recentring windows and fits) | 123.8 |
