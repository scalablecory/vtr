# servo tests

The evidence behind the Verification summary in `../README.md`.

## servo_test

`tests/servo_test.cpp`: the PI loop removes a frequency offset from a simulated oscillator
and settles in its time constant; anti-windup keeps the integrator bounded through a long
saturation and the loop recovers at the new limit at once; slew limits, bumpless gain
changes and hand-over; sigma-delta averages within two codes of the request at every step,
exact recovery after saturation, and second-order shaping (CIC^2-filtered error less than
half of first order's); the EFC model learns a quadratic tuning curve from noisy data with
a 20%-wrong prior and inverts it within 3e-12, and takes a measured gain at a code
(`set_gain`) keeping its curvature and level; nine runs of three days at one setting leave
its slope within 5% (what five measurements can tell) and its level within 1 ppb, and a
number that is not finite teaches it nothing (`mutations.json`); the NCO realizes 1/38 of an addend step on
average; feed-forward learns a temperature coefficient.

## servo_steering_test

`tests/servo_steering_test.cpp`: `clock_steering` gives `pi_controller`'s output within
1e-17 while neither is at its limit; a minute of measurements that are 1 s wrong leaves the
learned rate as it was, and at the limit the way back is still learned; intervals of 1 s to
3000 s with a time constant of 30 s all come to rest within 1 us; ten silent minutes, a new
time constant and a known rate; the time at the limit and the count of refusals.
`controller` with effects of 0.02 to 5 and a negative one. `knob` inverts a bent curve
within 1e-3 ppm, puts one measurement on the level and not on the pull, and after 43,200
measurements at one setting has its pull within 5% and follows 9 ppb of aging within 3.
`between_steps` averages within half a step at every call. Each has its mutations in
`mutations.json`.

## two_dac_test

`tests/servo_two_dac_test.cpp`, with the HAT's numbers (16-bit coarse DAC over 4 V, 16-bit
fine DAC over 40 mV, 1 ppm/V: 6.1e-13 a fine code, 100 fine codes a coarse one, 100 s
coarse filter, excursion bound 1e-11), against a pin model whose ratio, filter and fine
gain are set apart from the actuator's:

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

Mutations tried with `tools/mutate.py`, all killed (they are not kept in a specification
file): no fine compensation (open and closed loop); the compensation stepped at once, or
the filter's end value instead of its interval average; steps not sized to the bound
(ratio and time-constant cases); the time-constant or first-interval term left out of the
size; no ratio learning (recentring and calibration); the fine-gain bias not counted; the
applied fine codes not removed from the measurement; chained windows not moved into the
next step's frame; the coarse step not limited to the range; the saturation side not
mapped through the gain's sign; no dither; a non-finite request not held; a too-wide ratio
accepted; a refused measurement not counted.
