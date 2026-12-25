# audio-meter tests

The evidence behind the Verification summary in `../README.md`. Every signal is made by
the test from its description; no recording is in the tree.

## audio_meter_loudness_test

`tests/audio_meter_loudness_test.cpp`, 17 cases. Under an emulator (linux-aarch64) the EBU's
moving signals begin at every fifth place and the gates' reference is in `double`, not `long
double`; every other preset runs all of it.

- **EBU Tech 3341 (November 2023), table 1:** signals 1 to 6, 9 and 12 within 0.1 LU at 48
  and 44.1 kHz; 10, 11, 13 and 14, whose tones begin at any multiple of 20 ms or 150 ms.
  They are why a reading steps 10 ms and not 100. Signals 7 and 8 are recordings.
- **The filters:** at 48 kHz against tables 1 and 2 of BS.1770-6, by the formulas that
  make every other rate's; at 96 kHz the response of tables 4 and 5; the low-pass against
  the 151 numbers of table 6; the loudness of a tone at each rate against 48 kHz. Noise at
  88.2, 96 and 192 kHz reads what a program with each tap for each sample finds, to 1e-9 LU.
- **The gates:** `integrated` against a program in the test that keeps every block, on a
  sound with a level that wanders across both gates.
- The same bits in any pieces, samples that are no numbers, refusals by name, `sizeof`.

## audio_meter_peak_test

`tests/audio_meter_peak_test.cpp`, 11 cases. Signals 15 to 23 of the same table within
+0.2 and -0.4 dB, at four rates. Tones up to 0.45 of the rate, whose peak lies between two
samples, and the filter of each of the seven places by itself, within 0.04 dB. The peak at
the very end, which `finish` finds. `meter` against `processor`, and NaN as silence.
`frame_peak` finds what `true_peak` finds, at the frame that it belongs to. 150 short noises
at three rates read, to the bit, what a program with each tap for each sample finds.

## audio_meter_test

`tests/test.cpp`, 4 cases: long-double references across float32 maximum and subnormal
values, cancellation, independent stereo counts, atomic bad-channel rejection, corrupted
state, aliasing, counter exhaustion, reset and a failed rebind; a text and an `errc` for
each error.

## audio_meter_fuzz

`fuzz/audio_meter_fuzz.cpp`: a form and samples of any bits, in any pieces. Readings are
finite, and equal those of a second set of meters that got the sound in other pieces. An
input is at most 32000 frames, and 4096 above 48 kHz, where each sample costs a filter of
hundreds of taps.

## Mutations

`tests/mutations.json`, run with `tools/mutate.py --spec`. Two entries for `processor` are
kept in the composition's spec, `tools/audio-artifacts/mutations.json`. The allocation,
FMA, WAV observer and CLI evidence is in
`research/projects/contour/artifact-validation.md`.
