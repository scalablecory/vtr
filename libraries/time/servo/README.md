# servo

Status: experimental (0.1.0). Decision 0032.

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

The estimator (Kalman filter) decides what correction is wanted; these turn it into
codes and keep the integrator honest when the actuator saturates. The GPSDO composes
them (`gpsdo` library).

Example: `examples/steer.cpp` (a PI loop removing a phase error, realized through a
dithered EFC DAC and an NCO addend).

Untrusted input: none (control values, not bytes)
Footprint gate: `servo_footprint`

## Not supported
PID derivative action (phase measurements are too noisy for it), LQR/LQG gain design,
gain scheduling policy (the caller switches gains bumplessly with `set_gains`), sigma-delta
orders above 2.

## Ownership, cancellation, allocation
Values only; no allocation.

## Limits and frames
- `sigma_delta`: requests with up to 30 fraction bits and codes within int64 after
  scaling (2^33 codes at 30 bits).
- `efc_model`: frequencies are learned in units of the nominal pull given at
  construction; the RLS covariance is capped (no windup without excitation).

## Known hazards
- **A wrong EFC sign** (the oscillator rises with code where the model was told it falls)
  makes any loop unstable; the model learns the sign from data, but the loop must not
  start steering until the model has seen frequency at two codes.
- **Sigma-delta dither adds high-frequency phase noise** of about one code; choose the
  update rate and the DAC filter so it lies above the loop bandwidth.
- **Non-finite input is held, not reported.** `pi_controller::update` returns its last
  output for a NaN or infinite error or interval, and `nco_actuator::addend` its last
  addend; out-of-range requests saturate at the addend range. The caller sees no error,
  so count NaN at its source.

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

## Performance
`benchmarks/servo_bench.cpp` (`servo_bench`). 2026-12-09, Intel Core i7-4810MQ (Haswell,
2.8 GHz), Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs, not
pinned, under the machine lock at a load average of 1.0 to 1.2:

| Operation | ns/op |
|---|---|
| PI update | 36.6 |
| second-order sigma-delta code | 3.3 |
| EFC model learn + inverse | 127.2 |
