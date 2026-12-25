# Changelog: servo

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- A usage guide, `USAGE.md`, and its examples: a clock put right, the same loop with and
  without its limit, a brightness between two steps, a learned tuning curve, and a test
  over a hundred clocks. `examples/steer.cpp` is the first of them, rewritten.
- `clock_steering` and `controller` (a loop set up by names and units that says when it is
  at its limit and what it refused), `knob` and `between_steps`, over the classes that were
  there; the guide and its examples use them (decision 0249). `efc_model` takes an
  `efc_prior`; its defaults are what they were, and it is 24 bytes larger.
- Hazard named in the README: "One wild error empties `pi_controller`'s integrator."
- `efc_model` keeps its slope when it is told one setting for days: `forgetting` is the
  memory of the level, and the slope and the curvature have one a hundred times as long.
  It forgot all three alike, and after three days the slope had the wrong sign in three of
  nine simulated runs. What it learns from noisy measurements differs in the last digits.
  A code or a frequency that is not finite changes nothing (decision 0249).
- Hazards named in the README: "Second-order dither is wrong near the ends of the range".
- tests/two_dac_test.cpp renamed `tests/servo_two_dac_test.cpp` (the ctest name
  `two_dac_test` is unchanged); README to the `Names:` line and the fixed headings
  ("Not supported" after the hazards, "Benchmarks" for "Performance").
- Ad-hoc branch `gpsdo-hat` (L5): `two_dac_actuator`, a coarse and a fine DAC summed at
  one EFC pin; recentring without a frequency step through the coarse path's filter,
  steps sized to an excursion bound, the coarse-to-fine ratio learned online with its
  uncertainty, saturation reported.

- Phase 13: `efc_model::set_gain`, a gain measured at a code (the slope there), for
  `gpsdo::efc_dither` (decision 0055).
- Experimental: PI controller with anti-windup, slew limit and bumpless transfer;
  sigma-delta quantizers; learned EFC model; NCO actuator; learned feed-forward
  (decision 0032, proposed).
- Phase 8: `learned_feedforward` with a prior variance per coefficient; `efc_model`'s
  curvature has an informative prior, so two codes do not invent one (review NM-11);
  `nco_actuator` saturates out-of-range requests and holds through non-finite ones, and
  `pi_controller` refuses non-finite input (review NM-8).
