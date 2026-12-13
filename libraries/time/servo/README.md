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

Example: `examples/steer.cpp` (a PI loop removing a phase error, realized through a
dithered EFC DAC and an NCO addend).

Untrusted input: none (control values, not bytes)
Footprint gate: `servo_footprint`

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
PID derivative action (phase measurements are too noisy for it), LQR/LQG gain design,
gain scheduling policy (the caller switches gains bumplessly with `set_gains`), sigma-delta
orders above 2. In `two_dac_actuator`: learning the coarse filter's time constant (it is
configured, with a tolerated relative error), a ratio that drifts (with temperature or
age: the estimate's variance only shrinks), changing the fine gain while running (set it
from the EFC model at construction), and outlier rejection of the ratio estimates.

## Verification
`tests/servo_test.cpp` (`servo_test`): the PI loop removes a frequency offset from a
simulated oscillator and settles in its time constant; anti-windup keeps the integrator
bounded through a long saturation and the loop recovers at the new limit at once; slew
limits, bumpless gain changes and hand-over; sigma-delta averages within two codes of
the request at every step, exact recovery after saturation, and second-order shaping
(CIC^2-filtered error less than half of first order's); the EFC model learns a quadratic
tuning curve from noisy data with a 20%-wrong prior and inverts it within 3e-12, and
takes a measured gain at a code (`set_gain`) keeping its curvature and level; the NCO
realizes 1/38 of an addend step on average; feed-forward learns a temperature
coefficient.

`tests/servo_two_dac_test.cpp` (`two_dac_test`), with the HAT's numbers (16-bit coarse DAC over
4 V, 16-bit fine DAC over 40 mV, 1 ppm/V: 6.1e-13 a fine code, 100 fine codes a coarse
one, 100 s coarse filter, excursion bound 1e-11), against a pin model whose ratio,
filter and fine gain are set apart from the actuator's:
- exact ratio, open loop: 66 steps carry the coarse code 262 codes up; the phase error
  stays within the dither's (3.1e-13 s) and the frequency (100 s means) moves by under
  1e-15 across a step;
- a 1% ratio error, not learned: the frequency moves by 2.4e-12 per step, within the
  9.4e-12 the actuator predicts for its 4-code steps and the 1e-11 bound; learned from
  the steps: the ratio is 101 after the first fit, later steps move the frequency by
  under 1e-15 and grow from 4 to 29 codes, held there by the slope within their first
  second (instantaneous error 1.1e-11: the bound, the dither and the first step's error,
  which no loop removes in open loop);
- the coarse filter transient (a 40-code step, sampled at 20 Hz): phase within 6.1e-13 s;
  instantaneous error 1.19e-11, the dither plus the step's slope within its first second;
  a 10% time-constant error: steps of 3 codes, peak excursion 7.5e-12;
- calibration from 2e-12-noise measurements: sigma 0.106 after one +/-30-code step,
  0.0087 after twelve, estimate within 3 sigma of the truth; a 5% fine gain error still
  converges to the true ratio (103.00);
- saturation at both ends of both DACs, codes in range at every step, a request inside
  the range met at once, a PI loop limited to `range()` holding its integrator there;
  saturation sides with a negative gain; an invalid configuration (each requirement);
- the fine DAC's dither: running error within 0.6 codes (first order) and 1.1 (second),
  mean exact;
- closed loop with `pi_controller` (100 s) and a `clocksim` OCXO aging -2e-13/s, a 1%
  ratio error and 30 ps of measurement noise: 99 recentring steps, never saturated, the
  phase differs from an ideal continuous actuator's by at most 3.5e-11 s (bound times
  loop time constant: 1e-9 s).

Mutations (`tools/mutate.py`, all killed): no fine compensation (open and closed loop);
the compensation stepped at once, or the filter's end value instead of its interval
average; steps not sized to the bound (ratio and time-constant cases); the time-constant
or first-interval term left out of the size; no ratio learning (recentring and
calibration); the fine-gain bias not counted; the applied fine codes not removed from
the measurement; chained windows not moved into the next step's frame; the coarse step
not limited to the range; the saturation side not mapped through the gain's sign; no
dither; a non-finite request not held; a too-wide ratio accepted; a refused measurement
not counted.

## Benchmarks
`benchmarks/servo_bench.cpp` (`servo_bench`). 2026-12-09, Intel Core i7-4810MQ (Haswell,
2.8 GHz), Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs, not
pinned, under the machine lock at a load average of 1.0 to 1.2:

| Operation | ns/op |
|---|---|
| PI update | 36.6 |
| second-order sigma-delta code | 3.3 |
| EFC model learn + inverse | 127.2 |

Two-DAC update + observe (through recentring windows and fits): 2174 ns/op, 2026-12-12,
same machine and compiler, **not quiet** (load average 45 to 51, no machine lock); in the
same run the rows above took 132.4, 29.3 and 3272.8 ns, so this is a placeholder until it
is measured on a quiet machine.
