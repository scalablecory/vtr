# gain-curve tests

The evidence behind the Verification summary in `../README.md`.

## gain_curve_test

`tests/test.cpp`: hard and soft knee and the capped transfer against independent
long-double formulas, attenuation conversion, and invalid and unrepresentable domains.
`prepared_compression::reduction` and the one-shot `reduction(config, level_db)` are
both checked against the oracle.

## gain_curve_leveler_test

`tests/gain_curve_leveler_test.cpp`, 5 cases: `leveler` against the curve and the make-up
gain; levels that are infinite or no number; that the defaults leave a quiet sound exactly
as it is; impossible settings; `noexcept` for all of it.

## Mutations

Those of `leveler.hpp` are in `tests/mutations.json`. Four of `compression.hpp` are in the
composition's spec, `examples/contour-wav/dynamics-mutations.json` (`tools/mutate.py --spec
FILE` runs either). The profile, FMA, freestanding,
standalone and review results are in `plan/adhoc/smartvektor-patents.md`; the full
evidence and limits in `research/projects/contour/bass-dynamics-implementation.md`.
