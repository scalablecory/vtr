# audio-sample

Status: experimental (0.1.0).

Names: target `vtr::audio-sample`, include `<vtr/audio_sample/...>`, namespace
`vtr::audio_sample`.

Blocks of sound samples converted between the bytes that devices and files hold and
`float`. Portable, header-only and without allocation; it knows no container (`wav` does)
and does no I/O. [USAGE.md](USAGE.md) shows it in use.

- Unsigned 8-bit PCM, signed little-endian PCM of 16, 24 and 32 bits, IEEE float of 32 and
  64 bits.
- PCM of n bits scales by 2^(n-1): the most negative code is -1, the largest positive one
  just below 1. Encoding rounds to nearest, ties away from zero; 1 becomes the largest
  code.
- Float formats keep amplitudes above 1 and signed zero.
- A block is checked whole (format, sizes, overlap, each sample) before any output is
  written. A PCM sample outside -1 to 1 is refused, or limited with `clipping::hard`.

API: `vtr/audio_sample/convert.hpp` (`format`, `bytes_per_sample`, `decode`, `encode`,
`clipping`, `error` and its text, `describe`).

Examples: `examples/sample_first.cpp` (what each format costs),
`examples/sample_louder.cpp` (a raw stream turned up), `examples/sample_fade.cpp` (dither,
added by the caller), `examples/sample_refused.cpp` (what is refused),
`examples/sample_picture.cpp` (the guide's picture).

Untrusted input: the bytes `decode` takes; fuzzed by `audio_sample_fuzz`.
Footprint gate: `audio-sample_footprint`.

## Ownership, cancellation, allocation

Synchronous; the views are not retained after a call, and all storage is the caller's.
Nothing allocates or throws, and nothing is left in flight, so there is nothing to cancel.

### Errors

Every failure is a value, since a file or a device is a peer's input: `decode` and
`encode` return `error`, and have then written nothing.

## Limits and frames

- A block is as long as the spans the caller gives. No coroutine frames.
- Arithmetic assumes IEEE rounding to nearest and gradual underflow.

## Known hazards

- **Fewer bits without dither.** Integer formats add rounding error that follows the
  sound; the caller adds dither first (`examples/sample_fade.cpp`).
- **Hard clipping distorts.** `clipping::hard` flattens what is outside -1 to 1.
- **`float` holds 24 bits.** Decoding PCM of 32 bits or `float64` loses the low ones, and
  a tiny `float64` sample can become 0.

## Not supported

Samples with the high byte first, and 24 bits in four bytes (ALSA's `S24_LE`; `S24_3LE` is
`pcm_s24`). Resampling, device and file I/O, automatic loudness, dither and noise shaping,
and a sample that is split between two calls (`malformed_size`).

## Verification

`sample_test` checks every PCM16 code and transactional rejection; `audio_sample_fuzz`
takes any bytes in each format. Per-test evidence and the composition spec that holds this
library's mutations are in `tests/README.md`.

## Benchmarks

`benchmarks/bench.cpp` (`sample_bench`). No numbers recorded yet: the first baseline needs
a quiet machine.
