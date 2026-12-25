# audio-dynamics tests

The evidence behind the Verification summary in `../README.md`.

## dynamics_test

`tests/test.cpp`: rates and controls, exhausted and aliased storage and map failures, an
excited failed rebind, sustained analytic center gain, opposite-polarity stereo, onset
relief, separate groups, silence and reset, sticky, overflow and bypass faults, and that a
`workspace` has the sizes that `requirements` asks for.

## dynamics_control_test

`tests/control.cpp`: an independent long-double control oracle, repeated attacks,
independent relief timing, exact and retargeted ramps, and zero-amount updates.

## Cross-component tests

The Contour WAV simulation (`examples/contour-wav`) adds an independent long-double
full-frame reference; the native cross-component tests watch C and C++ allocations and
compare exact output and histories across moving windows, backpressure and zero budgets.

## Mutations

This library's mutations are kept in the composition's specs, which also hold the other
audio libraries' (each entry names its file and test):

- `examples/contour-wav/dynamics-mutations.json` (10 entries for this library),
- `examples/contour-wav/api-mutations.json` (8),
- `tools/audio-artifacts/mutations.json` (1),
- `libraries/media/audio-transition/tests/mutations.json` (1, for `workspace`).

Run each with `tools/mutate.py --spec <file>`.

## Measurements and reports

- `research/projects/contour/bass-dynamics-implementation.md`: measured harmonic, IMD
  and DC products and their limited test conditions; characterization, not a claim of
  perceptual transparency.
- `research/projects/contour/artifact-validation.md`: 732 primary and 594 supplemental
  settled cases, stale-history re-enable, independent alias references and measured
  causal onset recovery. Strong folding is confirmed at extreme near-Nyquist and
  microsecond settings; the runtime does not provide arbitrary full-band modulation
  antialiasing. That gap is open, and those products are not assumed desired character.
- `research/projects/contour/api-follow-through.md`: the API follow-through validation.
- The FMA, fuzz, profile, freestanding and standalone results are in
  `plan/adhoc/smartvektor-patents.md`.
