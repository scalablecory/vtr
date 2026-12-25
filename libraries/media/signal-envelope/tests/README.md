# signal-envelope tests

The evidence behind the Verification summary in `../README.md`.

## envelope_test

`tests/test.cpp`: independent long-double step and recurrence references, extreme convex
updates, and invalid, tiny and rounded-freeze domains.

## envelope_follower_test

`tests/signal_envelope_follower_test.cpp`, 10 cases: 1 - 1/e of the way after each time;
times of 0; the hold, begun again by each new peak; the loudest channel of each frame;
samples that are no numbers; the floor in decibels; exact silence at the end; impossible
settings; `noexcept` for all of it.

## envelope_ahead_test

`tests/signal_envelope_ahead_test.cpp`, 7 cases: against the smallest gain of the frames
around each, for frames of any gain; the straight line; the hold and the way back; a new
release while it runs; exactly 1 again after a loud frame; impossible settings.

## Mutations

Those of `follower.hpp` and `ahead.hpp` are in `tests/mutations.json`. Two of
`envelope.hpp` are in the composition's spec,
`examples/contour-wav/dynamics-mutations.json` (`tools/mutate.py --spec FILE` runs
either). The profile, FMA, freestanding, standalone and review results are in
`plan/adhoc/smartvektor-patents.md`; the full evidence and limits in
`research/projects/contour/bass-dynamics-implementation.md`.
