# signal-resample tests

The evidence behind the Verification summary in `../README.md`.

## signal_resample_test

`tests/signal_resample_test.cpp`, 15 cases.

- **The formula:** frames of a noise at eight pairs of rates against the sum that the
  filter's description gives, in `long double` and without a table: within 4e-7. Some 60
  frames of each pair, and 12 under an emulator (linux-aarch64). At each row of the table
  the weights are the row itself, and those of a place just after it within 2e-7.
- **Tones** at ten pairs of rates and four pitches, up to 0.458 of the lower rate: their size
  within 0.001 dB, no delay, and what is left when the tone is taken away under -130 dB.
- **Pitches that the lower rate cannot hold,** from just above its half: under -130 dB.
- **Counts:** how many frames come out for 0 to 1000 and for a day; `needed` against a block
  that is one frame short; a callback that calls `process` and `end` for every block, for
  signals that end at any place of one.
- The same bits in pieces of 1 to 1500 frames; channels against each alone; two rates that are
  the same; NaN, infinity and the ends of `float`; a new signal after an end, a reset or half
  an end; every refusal; half a frame, which panics.

## signal_resample_fuzz

`fuzz/signal_resample_fuzz.cpp`: any two rates (the usual ones by a byte, or any `double`), one
or two channels, any bits for samples. One resampler gets the signal at once and one in pieces;
both must give the same bits, finite ones, and as many frames as `length` and `needed` say. The
seeds with names were written by hand.
