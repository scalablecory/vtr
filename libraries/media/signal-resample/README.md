# signal-resample

Status: experimental (0.1.0). Decision 0247 items 21 and 22.

Names: target `vtr::signal-resample`, include `<vtr/signal_resample/...>`, namespace
`vtr::signal_resample`.

A signal at another sample rate, block by block: music from 44,100 to 48,000 samples a
second, a microphone's 48,000 to the 16,000 of a speech recognizer, or a sensor's 250 to
anything. It knows no sounds, files or effects; `audio` puts it into a chain.
[USAGE.md](USAGE.md) shows it in use.

- Any two rates from 1 to 4,000,000 a second, up to 256 times apart, with one quality.
- All its memory is inside, the same for any two rates, and known when it is compiled.
- It says how far it looks ahead, and exactly how many frames it needs for the next block.
- Nothing is shifted in time and nothing drifts: places are counted in whole numbers.
- The same signal gives the same samples in blocks of any size.
- A sample that is no number is silence, and counted.

API: `vtr/signal_resample/resampler.hpp` (`resampler`, `progress`, `refused`),
`vtr/signal_resample/error.hpp` (`error`, `describe`).

Examples: `examples/resample_file.cpp` (a WAV file at another rate),
`examples/resample_whistle.cpp` (a microphone for a speech recognizer),
`examples/resample_card.cpp` (a sound card that asks), `examples/resample_refused.cpp`
(rates that somebody typed), `examples/resample_picture.cpp` (the guide's picture).

Untrusted input: samples, and rates from a file; fuzzed by `signal_resample_fuzz`.
Footprint gate: `signal-resample_footprint`.

## Files

- `include/vtr/signal_resample/resampler.hpp`: `resampler` and `refused`.
- `include/vtr/signal_resample/error.hpp`: why two rates are refused, in words.
- `include/vtr/signal_resample/detail/filter.hpp`: what the filter is, and its weights for one
  place.
- `src/filter_table.cpp`: `resampler_filter_table`, computed by the compiler.

## Ownership, cancellation, allocation

A `resampler<Room>` holds all it works with, 1.8 KB for each channel, and refers to nothing of
the program's. It allocates nothing and starts nothing, so there is nothing to cancel. It
belongs to one thread at a time. The filter's table is one constant for the whole program.

`process`, `end`, `needed`, `length` and `reset` take no lock, throw nothing, and do a fixed
amount of work for each frame: 224 weights, of the input when the rate goes up and of the
output when it goes down.

### Errors

- The constructor throws `invalid_argument` with an `error`: `rate`, `ratio` or `channels`.
- `refused(from, to)` gives the same `rate` and `ratio` as a value, for rates from a file.
- `process` has no error. What is no number is silence, what comes out beyond `float` is the
  largest there is, and `replaced()` counts both. A block that ends inside a frame panics.

## Limits and frames

What it does to the signal, measured on tones that touch full scale, over ten pairs of rates
from 250 to 192,000:

| | measured | the tests hold |
|---|---|---|
| the loudness of a pitch, up to 0.458 of the lower rate (20.2 kHz at 44,100) | within 0.000001 dB | 0.001 dB |
| what is beside the tone: noise, and pitches that were not there | -141 dB at most | -130 dB |
| what the lower rate cannot hold and folds back | -143 dB at most | -130 dB |
| the time of a sample | within a millionth of the tone's swing | the same |

- From 0.458 to half of the lower rate, a pitch gets softer the higher it is.
- The window is 112 frames of the lower rate to each side: 2.5 ms between 44,100 and 48,000,
  7 ms at 16,000. Two rates that are the same have none, and give the input bit for bit.
- A rate is taken to a thousandth of a hertz. `needed` is exact for up to 2^30 frames.
- Float32 in and out. The sums are made in `double`. No coroutine frames.

## Known hazards

- **A click swings before itself.** The filter looks to both sides, so a sudden sound has a
  small wave before it too, at the edge of what the lower rate can hold. The guide has a
  picture.
- **A peak can come out higher.** Between two samples a wave can be higher than at them, and
  the new samples may lie there: 3 dB and more for some sounds. Leave room before a step to 16
  bits.
- **60 KB of table.** Any program that makes a `resampler` links `resampler_filter_table`.

## Not supported

- Two clocks that drift against each other: a ratio that changes while it runs.
- A choice of quality, or a filter with less delay.
- Samples other than float32 (`audio-sample` decodes them).

## Verification

- `signal_resample_test`: frames against the filter's formula in `long double`, tones and
  what is left beside them at ten pairs of rates, what folds, the number of frames, `needed`,
  pieces of any size, broken samples, and each refusal.
- `signal_resample_fuzz`: any rates, bits and cuts, against a second resampler.

`tests/README.md` has the evidence per test; the mutation spec is `tests/mutations.json`.

## Benchmarks

`signal_resample_bench` has blocks of 10 ms for four pairs of rates: the time on an AMD
Ryzen 9 5950X under WSL2 (2026-12-25, linux-clang, `tools/bench/collect.py --runs 5`,
under the measurement lock, 1-minute load 0.94 to 0.99, "before" 0.82 to 1.23), and the
instructions (`tools/perf/insn.py`, linux-clang, x86-64):

| 10 ms | µs, before | µs | instructions, before | instructions |
|---|---|---|---|---|
| 44,100 to 48,000, stereo | 64.8 | 62.3 | 1,023,565 | 943,119 |
| 48,000 to 44,100, stereo | 68.6 | 67.1 | 1,298,502 | 1,218,474 |
| 192,000 to 48,000, stereo | 253 | 169 | 5,037,270 | 3,374,087 |
| 48,000 to 16,000, one channel | 44.4 | 38.1 | 887,613 | 749,720 |

"Before" is before the resampler took a row of its table as it is where a frame's place is
that row's own. That spares it the curve between four rows. Where one rate is 2, 4 or 8 times
the other, every place is such a one; between 44,100 and 48,000 every fifth is. The sums
themselves already go over several samples at a time.

It costs so much from 192,000 since each frame that comes in counts for 224 of those that go
out, and four times as many come in.
