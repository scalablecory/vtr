# filter-design tests

The evidence behind the Verification summary in `../README.md`.

## filter_design_test

`tests/test.cpp`, five cases: normalized bands and the earlier transforms, with
independent long-double transfer and center-gain checks and polynomial reconstruction, and
the errors' texts.

## filter_design_named_test

`tests/filter_design_named_test.cpp`, 9 cases: each named filter against its analog
transfer function in `long double`, with the bilinear transform's own map of pitches, at
rates from 8 to 192 kHz; the Butterworth orders against their formula; impossible settings;
the pitch that is kept; `response_db` against the sections as they are defined, and against
a tone that was run through them.

## Mutations

`tests/mutations.json` has those of `named.hpp` and `response.hpp`. Three more are in the
composition's specs: `examples/contour-wav/mutations.json` (2) and
`examples/contour-wav/dynamics-mutations.json` (1). Run each with
`tools/mutate.py --spec <file>`. The FMA, mutation and composition evidence is in
`research/projects/smartvektor/wav-example.md`.
