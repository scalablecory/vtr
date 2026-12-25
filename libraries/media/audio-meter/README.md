# audio-meter

Status: experimental (0.1.0). Decision 0247 items 14 and 15.

Names: target `vtr::audio-meter`, include `<vtr/audio_meter/...>`, namespace
`vtr::audio_meter`.

Measures float32 sound as it goes by: the loudness in LUFS, the peak between the samples,
and for each channel the sample peak, the mean (the offset), the RMS level, and how many
samples there were and how many above full scale. It changes nothing in the sound. For a
whole sound in memory, `audio` has `loudness_of` and `true_peak_of`.
[USAGE.md](USAGE.md) shows it in use.

- Loudness of ITU-R BS.1770-6 (December 2026): momentary, short-term and integrated with
  both gates, at 8 to 192 kHz; one channel or two, or more that are named.
- True peak after its Annex 2, at 192 kHz and more.
- Blocks of any length give the same bits; a sample that is no number is silence, and
  counted.
- `processor`, underneath: one frame a call in memory of the caller's, taken by all
  channels or by none.
- Compensated binary64 sums, so that hours of sound add up; no finite sample overflows.

API:

- `vtr/audio_meter/meter.hpp`: `meter`, `reading`; `processor`, `requirements`,
  `channel_state`, `valid`, `fault`.
- `vtr/audio_meter/loudness.hpp`: `loudness`, `speakers`, `surround_5_1`, `surround_7_1`,
  `loudness_refused`.
- `vtr/audio_meter/true_peak.hpp`: `true_peak`.
- `vtr/audio_meter/frame_peak.hpp`: `frame_peak`, the same peak frame by frame, for a
  limiter.

Examples: `examples/meter_first.cpp` (a bad recording measured),
`examples/meter_match.cpp` (two songs made equally loud), `examples/meter_live.cpp`
(loudness while it plays), `examples/meter_bars.cpp` (a level meter in the terminal),
`examples/meter_refused.cpp` (sounds without a loudness), `examples/meter_picture.cpp`
(the guide's picture).

Untrusted input: samples of any bits; fuzzed by `audio_meter_fuzz`.
Footprint gate: `audio-meter_footprint`.

## Files

- `include/vtr/audio_meter/meter.hpp`: `meter`, and `processor` over the caller's memory.
- `include/vtr/audio_meter/loudness.hpp`: the loudness as it goes by, and its layouts.
- `include/vtr/audio_meter/true_peak.hpp`: the peak between the samples, and its filter.
- `include/vtr/audio_meter/frame_peak.hpp`: that peak for each frame, 16 frames late.
- `include/vtr/audio_meter/error.hpp`: why a meter refused.
- `include/vtr/audio_meter/detail/weighting.hpp`: the filters of the standard at any rate.

## Ownership, cancellation, allocation

`meter`, `loudness` and `true_peak` hold everything they need, and `sizeof` tells how
much: in stereo 128 bytes, 26 KB and 0.8 KB. A `loudness<2, 48000>`, which takes no higher
rates, has 18 KB. Under `processor` the caller owns one `channel_state` for each channel;
a bound processor borrows them until `unbind`, a new `bind` or its destruction, and only
it may change them meanwhile. No sound is kept. The calls are synchronous: nothing
allocates, and there is nothing to cancel. An object belongs to one thread at a time.

### Errors

- The constructors take a form that the program wrote, so they throw `invalid_argument`
  with an `error` for one that cannot be. `loudness_refused` says it without a throw, for
  the form of a file.
- Their `process` has no error: a sample that is no number is silence, and it returns how
  many. A block that ends inside a frame panics, and so does a channel that is not there.
- With `processor` every failure is a value: an `error`, and from `process` a `fault` that
  names the channel too. A refused frame leaves every channel as it was, and a refused
  `bind` the old binding.

## Limits and frames

- Loudness at 8000 to 192,000 samples a second; the others at 1 to 10,000,000.
- `integrated` keeps the powers of its blocks in 1000 classes of 0.1 dB. Only blocks in
  the one class where the relative gate falls can be on the wrong side of it.
- Each pitch weighs what it does at 48 kHz: to 0.014 dB at 8 kHz, 0.002 at 16 kHz and
  0.0001 from 44.1 kHz on. The standard's own table for 96 kHz is met to 0.001 dB.
- Above 48 kHz the standard's low-pass runs first, 301 samples long at 96 kHz and 601 at
  192 kHz, which costs more than all the rest and delays the readings by 1.6 ms.
- `true_peak` reads tones up to 0.45 of the rate right to +0.04 and -0.17 dB, and sees a
  peak between two samples 16 samples late; `finish` ends the sound.
- Readings in decibels end at -120.
- Counts are 64 bits wide; `processor` refuses the frame after 2^64 - 1. It checks the
  states before each frame. No coroutine frames.
- The error of the RMS level, relative, and of the offset, relative to the peak, are
  tested to 2e-12 against long double.

## Known hazards

- **A sample peak is not the highest place.** `sample_peak` and `peak_db` miss what lies
  between the samples, which is 3 dB and more for some sounds: `true_peak` is for that.
- **RMS is not loudness.** It weighs all pitches alike; two sounds of one level need not
  sound equally loud.
- **A forged state can pass.** The check of `processor` finds states that no sound could
  give, not ones that another program wrote with care.

## Not supported

The loudness range of EBU Tech 3342, loudness of objects and scenes (Annex 4), limiting
(`audio`), automatic gain, integer samples (`audio-sample` decodes them).

## Verification

- `audio_meter_loudness_test`: signals 1 to 6 and 9 to 14 of EBU Tech 3341 (November 2023)
  within its 0.1 LU, the filters against tables 1, 2, 4, 5 and 6 of BS.1770-6 and against
  48 kHz at ten rates, both gates against a program that keeps every block.
- `audio_meter_peak_test`: signals 15 to 23 within +0.2 and -0.4 dB; `meter` against
  `processor`; `frame_peak` against `true_peak`.
- `audio_meter_test`: `processor` against long-double references across float32 extremes,
  corrupted state, aliasing, counter exhaustion and a failed rebind.
- `audio_meter_fuzz`: any bits, in any pieces.
- Not tried: signals 7 and 8, two recordings that the EBU gives to be fetched, and the
  material of Report ITU-R BS.2217.

`tests/README.md` has the evidence per test; the mutation spec is `tests/mutations.json`.

## Benchmarks

`audio_meter_bench` on an AMD Ryzen 9 5950X under WSL2 (2026-12-25, linux-clang,
`tools/bench/collect.py --runs 5`, under the measurement lock, 1-minute load 0.82 to
1.23):

| | time |
|---|---|
| `processor`, one stereo float32 frame | 19.3 ns |
| `meter`, 10 ms of stereo at 48 kHz | 3.3 µs |
| `loudness`, 10 ms of stereo at 48 kHz | 3.2 µs |
| `loudness`, 10 ms of stereo at 96 kHz | about 42 µs (one run on a busy machine) |
| `true_peak`, 10 ms of stereo at 48 kHz | about 27 µs (one run on a busy machine) |

`loudness` costs far more than twice as much at 96 kHz as at 48, since it has one more
duty there. The two filters of the weighting are designed for each rate and cost the same
for a sample at any. But above 48 kHz BS.1770-6 asks for a low-pass before them, 301
samples long at 96 kHz, and it takes most of the time. It is worked out tap by tap over up
to 64 samples, which the compiler does several at a time, without the taps that are 0,
half of them at 96 kHz. By `tools/perf/insn.py` those 10 ms take 809,200 instructions.
Sample by sample with every tap they took 3,030,310, and 181 µs under the lock.

`true_peak` sums 32 samples for each of seven places between two, in the same way: 599,110
instructions, where sample by sample took 1,917,768, and 107 µs under the lock. None of
its taps is 0.

An i7-4810MQ took 46.2 ns for the first row (2026-12-16).
