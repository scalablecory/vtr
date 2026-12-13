# signal-envelope tests

The evidence behind the Verification summary in `../README.md`.

## envelope_test

`tests/test.cpp`: independent long-double step and recurrence references, extreme convex
updates, and invalid, tiny and rounded-freeze domains.

## Mutations

This library's mutations are kept in the composition's spec
`examples/contour-wav/dynamics-mutations.json` (2 entries for it; `tools/mutate.py
--spec examples/contour-wav/dynamics-mutations.json`). The profile, FMA, freestanding,
standalone and review results are in `plan/adhoc/smartvektor-patents.md`; the full
evidence and limits in `research/projects/contour/bass-dynamics-implementation.md`.
