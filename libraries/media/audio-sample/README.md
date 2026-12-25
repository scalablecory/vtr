# audio-sample

Status: experimental (0.1.0). Decision 0247 items 3, 4 and 7.

Names: target `vtr::audio-sample`, include `<vtr/audio_sample/...>`, namespace
`vtr::audio_sample`.

Sound samples converted between the bytes that devices and files hold and `float`, and the
words that the audio libraries share: a sound, its layout, and units for pitch, level and
time. Portable and header-only; it knows no container (`wav` does) and does no I/O.
[USAGE.md](USAGE.md) shows it in use.

- Unsigned 8-bit PCM, signed little-endian PCM of 16, 24 and 32 bits, IEEE float of 32 and
  64 bits.
- PCM of n bits scales by 2^(n-1): the most negative code is -1, the largest positive one
  just below 1. Encoding rounds to nearest, ties away from zero; 1 becomes the largest
  code. Float formats keep amplitudes above 1 and signed zero.
- `decode` and `encode` check a block whole (format, sizes, overlap, each sample) before any
  output is written. A PCM sample outside -1 to 1 is refused, or limited with
  `clipping::hard`.
- `decoder` takes bytes that are cut anywhere, and refuses no sample: what is no number is
  silence, what is beyond `float` the largest one, and it counts both.
- `encode` with a `dither` adds triangular noise for 8 and 16 bits, from the first sample
  that does not fit the format. It refuses no sample either, and says what it changed.
- `80_Hz`, `-3_dB` and `-16_LUFS` are types that no bare number becomes.

API:

- `vtr/audio_sample/convert.hpp`: `format`, `bytes_per_sample`, `decode`, `encode`,
  `clipping`, `error` and its text, `describe`.
- `vtr/audio_sample/decoder.hpp`: `decoder`.
- `vtr/audio_sample/dither.hpp`: `dither`, and `encode` with it.
- `vtr/audio_sample/name.hpp`: `name(format)`.
- `vtr/audio_sample/layout.hpp`: `form`, `layout`, `mono`, `stereo`.
- `vtr/audio_sample/sound.hpp`: `sound`.
- `vtr/audio_sample/units.hpp`: `hertz`, `decibels`, `lufs`, `duration`, and the literals.

Examples: `examples/sample_first.cpp` (what each format costs),
`examples/sample_louder.cpp` (a raw stream turned up), `examples/sample_pipe.cpp` (24 bits
to 8, from pieces of any size), `examples/sample_fade.cpp` (what dither does),
`examples/sample_refused.cpp` (what is refused), `examples/sample_picture.cpp` (the guide's
picture).

Untrusted input: the bytes that `decode` and `decoder` take; fuzzed by `audio_sample_fuzz`.
Footprint gate: `audio-sample_footprint`.

## Files

- `include/vtr/audio_sample/convert.hpp`: whole blocks, and the arithmetic of each format.
- `include/vtr/audio_sample/decoder.hpp`: bytes that come in pieces.
- `include/vtr/audio_sample/dither.hpp`: the noise, and `encode` with it.
- `include/vtr/audio_sample/name.hpp`: a format's name in words.
- `include/vtr/audio_sample/layout.hpp`: rate and channels, as a file has them and as a
  program writes them.
- `include/vtr/audio_sample/sound.hpp`: a sound in memory.
- `include/vtr/audio_sample/units.hpp`: units as types.

## Ownership, cancellation, allocation

Synchronous; the views are not retained after a call, and nothing is left in flight, so
there is nothing to cancel. Nothing allocates or throws, but for `sound`, which holds a
`std::vector`. A `decoder` and a `dither` belong to one sound and one thread.

### Errors

Every failure is a value, since a file or a device is a peer's input: `decode`, `encode`
and `decoder::feed` return `error`, and have then written nothing, taken nothing and used
no noise.

## Limits and frames

- A block is as long as the spans the caller gives. No coroutine frames.
- Arithmetic assumes IEEE rounding to nearest and gradual underflow.

## Known hazards

- **Fewer bits without dither.** `encode` without a `dither` adds rounding error that
  follows the sound.
- **Hard clipping distorts.** `clipping::hard`, and `encode` with a `dither`, flatten what is
  outside -1 to 1.
- **`float` holds 24 bits.** Decoding PCM of 32 bits or `float64` loses the low ones, and
  a tiny `float64` sample can become 0.
- **The noise of `dither` is no secret.** It is the same each time, so that the same sound
  gives the same bytes.

## Not supported

Samples with the high byte first, and 24 bits in four bytes (ALSA's `S24_LE`; `S24_3LE` is
`pcm_s24`). Resampling, device and file I/O, automatic loudness, noise shaping, and dither
for 24 bits, where a `float` has no more to give.

## Verification

- `sample_test`: every PCM16 code, and that a refused block changes nothing.
- `sample_sound_test`: pieces of every size give the samples of the whole; the mean and the
  power of the dithered error, whatever the sound; a sound that fits keeps its bits; the
  units against the logarithm; `noexcept` for each call of a sound's path.
- `audio_sample_fuzz` takes any bytes in each format, whole and in pieces.

The mutation spec is `tests/mutations.json`, with those of `convert.hpp` in
`examples/contour-wav/mutations.json`; `tests/README.md` has the evidence per test.

## Benchmarks

`benchmarks/bench.cpp` (`sample_bench`). No numbers recorded yet: the first baseline needs
a quiet machine.
