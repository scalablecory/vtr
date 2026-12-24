# Changelog: servo

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- A usage guide, `USAGE.md`, and its examples: a clock put right, the same loop with and
  without its limit, a brightness between two steps, a learned tuning curve, and a test
  over a hundred clocks. `examples/steer.cpp` is the first of them, rewritten.
- Hazards named in the README: "A tuning model fed at one setting forgets the slope",
  "Second-order dither is wrong near the ends of the range".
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
