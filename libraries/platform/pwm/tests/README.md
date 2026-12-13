# pwm tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/platform/pwm/tests/mutations.json`).

## Mutations not in mutations.json

- The minimum period not enforced in `quantize` (`if (p < min_ticks || p > max_ticks)`
  without `p < min_ticks`): `pwm_test`'s compile-time checks (its `static_assert`s on
  `quantize`) reject it, so the mutant does not build, which `tools/mutate.py` reports
  as `[INVALID]` rather than `[killed]`. Check it by hand: the build of `pwm_test` fails.
