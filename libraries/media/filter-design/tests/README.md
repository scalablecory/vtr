# filter-design tests

The evidence behind the Verification summary in `../README.md`.

## filter_design_test

`tests/test.cpp`, four cases: normalized bands and the earlier transforms, with
independent long-double transfer and center-gain checks and polynomial reconstruction.

## Mutations

This library's mutations are kept in the composition's specs:
`examples/contour-wav/mutations.json` (2 entries for it) and
`examples/contour-wav/dynamics-mutations.json` (1). Run each with
`tools/mutate.py --spec <file>`. The FMA, mutation and composition evidence is in
`research/projects/smartvektor/wav-example.md`.
