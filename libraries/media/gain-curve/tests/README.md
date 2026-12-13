# gain-curve tests

The evidence behind the Verification summary in `../README.md`.

## gain_curve_test

`tests/test.cpp`: hard and soft knee and the capped transfer against independent
long-double formulas, attenuation conversion, and invalid and unrepresentable domains.
`prepared_compression::reduction` and the one-shot `reduction(config, level_db)` are
both checked against the oracle.

## Mutations

This library's mutations are kept in the composition's spec
`examples/contour-wav/dynamics-mutations.json` (4 entries for it; `tools/mutate.py
--spec examples/contour-wav/dynamics-mutations.json`). The profile, FMA, freestanding,
standalone and review results are in `plan/adhoc/smartvektor-patents.md`; the full
evidence and limits in `research/projects/contour/bass-dynamics-implementation.md`.
